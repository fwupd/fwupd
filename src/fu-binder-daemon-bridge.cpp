/*
 * Copyright 2026 Harsha Muttavarapu <harshams@google.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#define G_LOG_DOMAIN "FuBinder"

#include "config.h"

#include <aidl/org/freedesktop/fwupd/BnFwupd.h>
#include <aidl/org/freedesktop/fwupd/BnFwupdEventListener.h>

#include <android/binder_auto_utils.h>
#include <android/binder_manager.h>

#include <algorithm>
#include <condition_variable>
#include <dlfcn.h>
#include <functional>
#include <gio/gunixoutputstream.h>
#include <memory>
#include <mutex>
#include <optional>
#include <queue>
#include <thread>
#include <unistd.h>
#include <vector>

#include "fu-binder-common.h"
#include "fu-binder-daemon-bridge.h"
#include "fu-binder-daemon.h"
#include "fu-context-private.h"
#include "fu-security-attrs-private.h"

namespace aidl_fwupd = aidl::org::freedesktop::fwupd;

/* qdata key used to attach the (single) bridge instance to the daemon object */
#define FU_BINDER_BRIDGE_QDATA_KEY "fu-binder-bridge"

/* bound the queue so a stuck or slow listener cannot make it grow without limit */
#define FU_BINDER_EVENT_QUEUE_MAX 1024

/*
 * Cap concurrent Binder threads blocked waiting on the GLib main thread so
 * worker threads remain available in the Binder pool for async oneway
 * callbacks (e.g. Android Bluetooth GATT) even if clients burst IFwupd RPCs
 * during a long operation such as install().
 */
#define FU_BINDER_MAIN_THREAD_MAX_WAITERS 8

static aidl_fwupd::FwupdProperties
FwupdProperties_to_AIDL(FuBinderDaemon *self)
{
	FuEngine *engine = fu_daemon_get_engine(FU_DAEMON(self));
	FuContext *ctx = fu_engine_get_context(engine);
	aidl_fwupd::FwupdProperties p;
	const gchar *host_vendor = fu_engine_get_host_vendor(engine);
	const gchar *host_product = fu_engine_get_host_product(engine);
	const gchar *host_machine_id = fu_engine_get_host_machine_id(engine);
	g_autofree gchar *host_security_id = NULL;
	g_autofree gchar *host_bkc = fu_context_get_host_bkcs_as_str(ctx);
	p.daemonVersion = PACKAGE_VERSION;
	if (host_bkc != NULL)
		p.hostBkc = host_bkc;
	if (host_vendor != NULL)
		p.hostVendor = host_vendor;
	if (host_product != NULL)
		p.hostProduct = host_product;
	if (host_machine_id != NULL)
		p.hostMachineId = host_machine_id;
	host_security_id = fu_engine_get_host_security_id(engine, NULL);
	if (host_security_id != NULL)
		p.hostSecurityId = host_security_id;
	p.tainted = FALSE;
	p.interactive = FALSE;
	p.onlyTrusted = fu_context_get_config_bool(ctx, "OnlyTrusted");
	p.pendingReboot = fu_context_has_flag(ctx, FU_CONTEXT_FLAG_PENDING_REBOOT);
	p.status = fu_daemon_get_status(FU_DAEMON(self));
	p.percentage = fu_daemon_get_percentage(FU_DAEMON(self));
	p.batteryLevel = fu_context_get_battery_level(ctx);
	p.batteryThreshold = fu_context_get_battery_threshold(ctx);
	return p;
}

static std::vector<aidl_fwupd::FwupdHwid>
fu_binder_daemon_get_hwids_as_AIDL(FuBinderDaemon *self)
{
	FuEngine *engine = fu_daemon_get_engine(FU_DAEMON(self));
	FuContext *ctx = fu_engine_get_context(engine);
	FuHwids *hwids = fu_context_get_hwids(ctx);
	g_autoptr(GPtrArray) chid_keys = fu_hwids_get_chid_keys(hwids);
	g_autoptr(GPtrArray) hwid_keys = fu_hwids_get_keys(hwids);
	std::vector<aidl_fwupd::FwupdHwid> vec;

	for (guint i = 0; i < hwid_keys->len; i++) {
		const gchar *hwid_key = (const gchar *)g_ptr_array_index(hwid_keys, i);
		const gchar *value = fu_hwids_get_value(hwids, hwid_key);
		if (value == NULL)
			continue;
		aidl_fwupd::FwupdHwid hwid;
		hwid.key = hwid_key;
		hwid.value = value;
		vec.push_back(hwid);
	}
	for (guint i = 0; i < chid_keys->len; i++) {
		const gchar *key = (const gchar *)g_ptr_array_index(chid_keys, i);
		const gchar *keys = NULL;
		g_autofree gchar *guid = NULL;

		/* get the GUID */
		keys = fu_hwids_get_replace_keys(hwids, key);
		if (keys == NULL)
			continue;
		guid = fu_hwids_get_guid(hwids, key, NULL);
		if (guid == NULL)
			continue;
		aidl_fwupd::FwupdHwid hwid;
		hwid.key = keys;
		hwid.value = guid;
		vec.push_back(hwid);
	}
	return vec;
}

class FwupdBinderBridge : public aidl_fwupd::BnFwupd
{
	FuBinderDaemon *m_daemon;

	/* registered client listeners, and the lock protecting them */
	std::vector<std::shared_ptr<aidl_fwupd::IFwupdEventListener>> m_listeners;
	std::mutex m_listeners_mutex;

	/* background worker used to deliver events to listeners without blocking
	 * the caller (typically the engine running on the main loop) */
	std::queue<std::function<void()>> m_event_queue;
	std::mutex m_event_mutex;
	std::condition_variable m_event_cv;
	std::thread m_event_thread;
	bool m_event_thread_started = false;
	bool m_event_stop = false;

	/* marshaling incoming Binder thread-pool calls onto the GLib main thread
	 * so FuEngine remains single-threaded while Binder worker threads stay
	 * free to deliver async callbacks (e.g. Android Bluetooth GATT) */
	struct MainInvokeBase {
		std::mutex mutex;
		std::condition_variable cv;
		bool running = false;
		bool done = false;
		bool cancelled = false;
	};
	template <typename Ret> struct MainInvokeState : MainInvokeBase {
		std::shared_ptr<FwupdBinderBridge> bridge;
		uid_t calling_uid = 0;
		pid_t calling_pid = 0;
		Ret result;
		std::function<Ret()> fn;
	};
	GMainContext *m_main_ctx = NULL;
	GThread *m_main_thread = NULL;
	std::mutex m_main_mutex;
	std::vector<std::weak_ptr<MainInvokeBase>> m_pending_invokes;
	size_t m_active_main_waiters = 0;
	bool m_main_stop = false;

	struct CallerGuard {
		FuBinderDaemon *daemon;
		FuBinderCaller prev;
		CallerGuard(FuBinderDaemon *d, uid_t uid, pid_t pid) : daemon(d)
		{
			fu_binder_daemon_push_caller(daemon, uid, pid, &prev);
		}
		~CallerGuard() { fu_binder_daemon_pop_caller(daemon, &prev); }
	};

	template <typename Ret, typename Func>
	Ret
	run_on_main_thread_raw(Ret shutdown_val, Ret busy_val, Func &&fn)
	{
		uid_t calling_uid = AIBinder_getCallingUid();
		pid_t calling_pid = AIBinder_getCallingPid();
		GMainContext *main_ctx = m_main_ctx;

		if (g_thread_self() == m_main_thread) {
			{
				std::lock_guard<std::mutex> lock(m_main_mutex);
				if (m_main_stop)
					return shutdown_val;
			}
			CallerGuard caller_guard(m_daemon, calling_uid, calling_pid);
			return fn();
		}

		auto state = std::make_shared<MainInvokeState<Ret>>();
		state->bridge = this->ref<FwupdBinderBridge>();
		state->calling_uid = calling_uid;
		state->calling_pid = calling_pid;
		state->result = std::move(shutdown_val);
		state->fn = std::forward<Func>(fn);

		{
			std::lock_guard<std::mutex> lock(m_main_mutex);
			if (m_main_stop)
				return std::move(state->result);
			if (m_active_main_waiters >= FU_BINDER_MAIN_THREAD_MAX_WAITERS)
				return busy_val;
			m_active_main_waiters++;
			m_pending_invokes.erase(
			    std::remove_if(m_pending_invokes.begin(),
					   m_pending_invokes.end(),
					   [](const auto &w) { return w.expired(); }),
			    m_pending_invokes.end());
			m_pending_invokes.push_back(state);
		}

		struct WaiterGuard {
			FwupdBinderBridge *bridge;
			~WaiterGuard()
			{
				std::lock_guard<std::mutex> lock(bridge->m_main_mutex);
				bridge->m_active_main_waiters--;
			}
		} waiter_guard{this};

		auto *holder = new std::shared_ptr<MainInvokeState<Ret>>(state);
		GSource *source = g_idle_source_new();
		g_source_set_priority(source, G_PRIORITY_DEFAULT);
		g_source_set_callback(
		    source,
		    [](gpointer user_data) -> gboolean {
			    auto &st =
				*static_cast<std::shared_ptr<MainInvokeState<Ret>> *>(user_data);
			    {
				    std::lock_guard<std::mutex> main_lk(st->bridge->m_main_mutex);
				    std::lock_guard<std::mutex> st_lk(st->mutex);
				    if (st->bridge->m_main_stop || st->cancelled)
					    return G_SOURCE_REMOVE;
				    st->running = true;
			    }
			    Ret res = [&]() {
				    CallerGuard caller_guard(st->bridge->m_daemon,
							     st->calling_uid,
							     st->calling_pid);
				    return st->fn();
			    }();
			    {
				    std::lock_guard<std::mutex> st_lk(st->mutex);
				    st->result = std::move(res);
				    st->done = true;
				    st->cv.notify_one();
			    }
			    return G_SOURCE_REMOVE;
		    },
		    holder,
		    [](gpointer user_data) {
			    auto *ptr =
				static_cast<std::shared_ptr<MainInvokeState<Ret>> *>(user_data);
			    auto st = *ptr;
			    delete ptr;
			    std::lock_guard<std::mutex> st_lk(st->mutex);
			    if (!st->done) {
				    st->cancelled = true;
				    st->done = true;
				    st->cv.notify_one();
			    }
		    });
		g_source_attach(source, main_ctx);
		g_source_unref(source);

		std::unique_lock<std::mutex> st_lk(state->mutex);
		state->cv.wait(st_lk, [&state] { return state->done; });
		return std::move(state->result);
	}

	template <typename Func>
	::ndk::ScopedAStatus
	run_on_main_thread(Func &&fn)
	{
		return run_on_main_thread_raw(
		    ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
			FWUPD_ERROR_INTERNAL,
			"daemon is shutting down"),
		    ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
			FWUPD_ERROR_BUSY,
			"daemon busy processing another request"),
		    std::forward<Func>(fn));
	}

	void
	event_worker_loop()
	{
		while (true) {
			std::function<void()> task;
			{
				std::unique_lock<std::mutex> lock(m_event_mutex);
				m_event_cv.wait(lock, [this] {
					return !m_event_queue.empty() || m_event_stop;
				});
				/* drain anything left, then exit once asked to stop */
				if (m_event_queue.empty() && m_event_stop)
					break;
				task = std::move(m_event_queue.front());
				m_event_queue.pop();
			}
			task();
		}
	}

	void
	enqueue_event(std::function<void()> task)
	{
		{
			std::lock_guard<std::mutex> lock(m_event_mutex);
			if (m_event_stop)
				return;
			if (!m_event_thread_started) {
				m_event_thread =
				    std::thread(&FwupdBinderBridge::event_worker_loop, this);
				m_event_thread_started = true;
			}
			/* drop the oldest event to keep the most recent state */
			if (m_event_queue.size() >= FU_BINDER_EVENT_QUEUE_MAX) {
				m_event_queue.pop();
				g_warning("Binder event queue full, dropping oldest event");
			}
			m_event_queue.push(std::move(task));
		}
		m_event_cv.notify_one();
	}

	template <typename Func>
	void
	broadcast_to_listeners(Func callback)
	{
		std::vector<std::shared_ptr<aidl_fwupd::IFwupdEventListener>> listeners;
		std::vector<std::shared_ptr<aidl_fwupd::IFwupdEventListener>> dead;

		/* take a snapshot so the (potentially blocking) Binder calls are made
		 * without the lock held */
		{
			std::lock_guard<std::mutex> lock(m_listeners_mutex);
			listeners = m_listeners;
		}

		/* perform the Binder calls outside the lock */
		for (auto &listener : listeners) {
			if (!listener)
				continue;
			auto status = callback(listener);
			if (!status.isOk() && status.getStatus() == STATUS_DEAD_OBJECT)
				dead.push_back(listener);
		}

		/* drop any listeners that died, under a second short lock */
		if (!dead.empty()) {
			std::lock_guard<std::mutex> lock(m_listeners_mutex);
			for (auto &listener : dead) {
				m_listeners.erase(
				    std::remove(m_listeners.begin(), m_listeners.end(), listener),
				    m_listeners.end());
			}
		}
	}

      public:
	explicit FwupdBinderBridge(FuBinderDaemon *daemon) : m_daemon(daemon)
	{
		FuEngine *engine = fu_daemon_get_engine(FU_DAEMON(daemon));
		FuContext *ctx = (engine != NULL) ? fu_engine_get_context(engine) : NULL;
		GMainContext *main_ctx = (ctx != NULL) ? fu_context_get_main_context(ctx) : NULL;
		m_main_ctx =
		    g_main_context_ref(main_ctx != NULL ? main_ctx : g_main_context_default());
		m_main_thread = g_thread_self();
	}
	~FwupdBinderBridge() override
	{
		shutdown();
		g_clear_pointer(&m_main_ctx, g_main_context_unref);
	}

	/* stop and join the worker thread and cancel any pending main-thread invokes */
	void
	shutdown()
	{
		{
			std::lock_guard<std::mutex> lock(m_main_mutex);
			m_main_stop = true;
			for (auto &weak_st : m_pending_invokes) {
				if (auto st = weak_st.lock()) {
					std::lock_guard<std::mutex> st_lk(st->mutex);
					if (!st->running) {
						st->cancelled = true;
						st->done = true;
						st->cv.notify_all();
					}
				}
			}
			m_pending_invokes.clear();
		}
		{
			std::lock_guard<std::mutex> lock(m_event_mutex);
			if (!m_event_thread_started)
				return;
			m_event_stop = true;
		}
		m_event_cv.notify_all();
		if (m_event_thread.joinable())
			m_event_thread.join();
		m_event_thread_started = false;
	}

	binder_status_t
	dump(int fd, const char ** /*args*/, uint32_t /*numArgs*/) override
	{
		return run_on_main_thread_raw<binder_status_t>(
		    STATUS_DEAD_OBJECT,
		    STATUS_WOULD_BLOCK,
		    [&]() {
			    fu_binder_daemon_reset_idle(m_daemon);
			    g_autofree gchar *json =
				fwupd_codec_to_json_string(FWUPD_CODEC(m_daemon),
							   FWUPD_CODEC_FLAG_TRUSTED,
							   NULL);
			    if (json != NULL) {
				    g_autoptr(GOutputStream) stream =
					g_unix_output_stream_new(fd, FALSE);
				    g_autoptr(GError) error = NULL;
				    if (!g_output_stream_write_all(stream,
								   json,
								   strlen(json),
								   NULL,
								   NULL,
								   &error))
					    g_warning("failed to write dumpsys output: %s",
						      error->message);
			    }
			    return STATUS_OK;
		    });
	}

	void
	emit_device_added(FwupdDevice *device)
	{
		aidl_fwupd::FwupdDevice d = fu_binder_device_to_aidl(device);
		enqueue_event([this, d]() {
			broadcast_to_listeners(
			    [d](auto &listener) { return listener->onDeviceAdded(d); });
		});
	}

	void
	emit_device_removed(FwupdDevice *device)
	{
		aidl_fwupd::FwupdDevice d = fu_binder_device_to_aidl(device);
		enqueue_event([this, d]() {
			broadcast_to_listeners(
			    [d](auto &listener) { return listener->onDeviceRemoved(d); });
		});
	}

	void
	emit_device_changed(FwupdDevice *device)
	{
		aidl_fwupd::FwupdDevice d = fu_binder_device_to_aidl(device);
		enqueue_event([this, d]() {
			broadcast_to_listeners(
			    [d](auto &listener) { return listener->onDeviceChanged(d); });
		});
	}

	void
	emit_device_request(FwupdRequest *request)
	{
		aidl_fwupd::FwupdRequest r = fu_binder_request_to_aidl(request);
		enqueue_event([this, r]() {
			broadcast_to_listeners(
			    [r](auto &listener) { return listener->onDeviceRequest(r); });
		});
	}

	void
	emit_changed()
	{
		aidl_fwupd::FwupdProperties p = FwupdProperties_to_AIDL(m_daemon);
		enqueue_event([this, p]() {
			broadcast_to_listeners(
			    [p](auto &listener) { return listener->onPropertiesChanged(p); });
		});
	}

	::ndk::ScopedAStatus
	getDevices(std::vector<aidl_fwupd::FwupdDevice> *_aidl_return) override
	{
		return run_on_main_thread([&]() -> ::ndk::ScopedAStatus {
			FuEngine *engine = fu_daemon_get_engine(FU_DAEMON(m_daemon));
			g_autoptr(GError) error = NULL;
			g_autoptr(GPtrArray) devices = NULL;

			if (!fu_binder_daemon_authorize(m_daemon,
							"org.freedesktop.fwupd.get-devices",
							&error)) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			devices = fu_engine_get_devices(engine, &error);
			if (devices == NULL) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			for (size_t i = 0; i < devices->len; i++) {
				FwupdDevice *device = FWUPD_DEVICE(g_ptr_array_index(devices, i));
				_aidl_return->push_back(fu_binder_device_to_aidl(device));
			}
			return ::ndk::ScopedAStatus::ok();
		});
	}

	::ndk::ScopedAStatus
	install(const aidl_fwupd::FwupdInstallRequest &in_request) override
	{
		return run_on_main_thread([&]() -> ::ndk::ScopedAStatus {
			g_info("received install request for device %s", in_request.id.c_str());

			/* this may be -1 if we're relying on AllowFilenameHintForLocal */
			int engine_fd = in_request.firmwareFd.get();

			g_autoptr(GError) error = NULL;
			const gchar *filename_hint = NULL;

			if (in_request.filenameHint.has_value())
				filename_hint = in_request.filenameHint.value().c_str();
			if (!fu_binder_daemon_perform_install_bridge(m_daemon,
								     in_request.id.c_str(),
								     engine_fd,
								     in_request.flags,
								     filename_hint,
								     &error)) {
				std::string err_msg = error ? error->message
							    : "Unknown engine error";
				int err_code = error ? error->code : -1;
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    err_code,
				    err_msg.c_str());
			}

			return ::ndk::ScopedAStatus::ok();
		});
	}

	::ndk::ScopedAStatus
	installBlob(const std::string &in_id,
		    const ::ndk::ScopedFileDescriptor &in_fd,
		    const std::optional<std::string> &in_filenameHint,
		    const std::optional<std::string> &in_version) override
	{
		return run_on_main_thread([&]() -> ::ndk::ScopedAStatus {
			g_autoptr(GError) error = NULL;

			g_info("received install blob request for device %s", in_id.c_str());
			if (!fu_binder_daemon_write_blob_bridge(
				m_daemon,
				in_id.c_str(),
				in_fd.get(),
				in_filenameHint.has_value() ? in_filenameHint.value().c_str()
							    : NULL,
				in_version.has_value() ? in_version.value().c_str() : NULL,
				&error)) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			return ::ndk::ScopedAStatus::ok();
		});
	}

	::ndk::ScopedAStatus
	addEventListener(
	    const std::shared_ptr<aidl_fwupd::IFwupdEventListener> &in_listener) override
	{
		return run_on_main_thread([&]() -> ::ndk::ScopedAStatus {
			/* reset rather than inhibit idle: Android caches client processes after UI
			 * close, so linkToDeath would keep the daemon alive indefinitely */
			fu_binder_daemon_reset_idle(m_daemon);
			if (in_listener) {
				std::lock_guard<std::mutex> lock(m_listeners_mutex);
				m_listeners.push_back(in_listener);
				g_info("successfully registered a new client listener");
			}
			return ::ndk::ScopedAStatus::ok();
		});
	}

	::ndk::ScopedAStatus
	getUpdates(const std::string &in_deviceId,
		   std::vector<aidl_fwupd::FwupdRelease> *_aidl_return) override
	{
		return run_on_main_thread([&]() -> ::ndk::ScopedAStatus {
			FuEngine *engine = fu_daemon_get_engine(FU_DAEMON(m_daemon));
			g_autoptr(FuEngineRequest) request =
			    fu_binder_daemon_create_request(m_daemon);
			g_autoptr(GError) error = NULL;
			g_autoptr(GPtrArray) releases = NULL;

			if (!fu_binder_daemon_authorize(m_daemon,
							"org.freedesktop.fwupd.get-upgrades",
							&error)) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			releases =
			    fu_engine_get_upgrades(engine, request, in_deviceId.c_str(), &error);
			if (releases == NULL) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			for (guint i = 0; i < releases->len; i++) {
				FwupdRelease *release =
				    FWUPD_RELEASE(g_ptr_array_index(releases, i));
				_aidl_return->push_back(fu_binder_release_to_aidl(release));
			}
			return ::ndk::ScopedAStatus::ok();
		});
	}

	::ndk::ScopedAStatus
	getReleases(const std::string &in_deviceId,
		    std::vector<aidl_fwupd::FwupdRelease> *_aidl_return) override
	{
		return run_on_main_thread([&]() -> ::ndk::ScopedAStatus {
			FuEngine *engine = fu_daemon_get_engine(FU_DAEMON(m_daemon));
			g_autoptr(FuEngineRequest) request =
			    fu_binder_daemon_create_request(m_daemon);
			g_autoptr(GError) error = NULL;
			g_autoptr(GPtrArray) releases = NULL;

			if (!fu_binder_daemon_authorize(m_daemon,
							"org.freedesktop.fwupd.get-releases",
							&error)) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			releases =
			    fu_engine_get_releases(engine, request, in_deviceId.c_str(), &error);
			if (releases == NULL) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			for (guint i = 0; i < releases->len; i++) {
				FwupdRelease *release =
				    FWUPD_RELEASE(g_ptr_array_index(releases, i));
				_aidl_return->push_back(fu_binder_release_to_aidl(release));
			}
			return ::ndk::ScopedAStatus::ok();
		});
	}

	::ndk::ScopedAStatus
	getRemotes(std::vector<aidl_fwupd::FwupdRemote> *_aidl_return) override
	{
		return run_on_main_thread([&]() -> ::ndk::ScopedAStatus {
			FuEngine *engine = fu_daemon_get_engine(FU_DAEMON(m_daemon));
			g_autoptr(GError) error = NULL;
			g_autoptr(GPtrArray) remotes = NULL;

			if (!fu_binder_daemon_authorize(m_daemon,
							"org.freedesktop.fwupd.get-remotes",
							&error)) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			remotes = fu_engine_get_remotes(engine, &error);
			if (remotes == NULL) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			for (size_t i = 0; i < remotes->len; i++) {
				FwupdRemote *remote = FWUPD_REMOTE(g_ptr_array_index(remotes, i));
				_aidl_return->push_back(fu_binder_remote_to_aidl(remote));
			}
			return ::ndk::ScopedAStatus::ok();
		});
	}

	::ndk::ScopedAStatus
	getHwids(std::vector<aidl_fwupd::FwupdHwid> *_aidl_return) override
	{
		return run_on_main_thread([&]() -> ::ndk::ScopedAStatus {
			g_autoptr(GError) error = NULL;
			if (!fu_binder_daemon_authorize(m_daemon,
							"org.freedesktop.fwupd.get-hwids",
							&error)) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			*_aidl_return = fu_binder_daemon_get_hwids_as_AIDL(m_daemon);
			return ::ndk::ScopedAStatus::ok();
		});
	}

	::ndk::ScopedAStatus
	getPlugins(std::vector<aidl_fwupd::FwupdPlugin> *_aidl_return) override
	{
		return run_on_main_thread([&]() -> ::ndk::ScopedAStatus {
			FuEngine *engine = fu_daemon_get_engine(FU_DAEMON(m_daemon));
			g_autoptr(GError) error = NULL;
			GPtrArray *plugins;

			if (!fu_binder_daemon_authorize(m_daemon,
							"org.freedesktop.fwupd.get-plugins",
							&error)) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			plugins = fu_engine_get_plugins(engine);
			for (size_t i = 0; i < plugins->len; i++) {
				FwupdPlugin *plugin = FWUPD_PLUGIN(g_ptr_array_index(plugins, i));
				_aidl_return->push_back(fu_binder_plugin_to_aidl(plugin));
			}
			return ::ndk::ScopedAStatus::ok();
		});
	}

	::ndk::ScopedAStatus
	getProtocols(std::vector<std::string> *_aidl_return) override
	{
		return run_on_main_thread([&]() -> ::ndk::ScopedAStatus {
			FuEngine *engine = fu_daemon_get_engine(FU_DAEMON(m_daemon));
			g_autoptr(GError) error = NULL;
			g_autoptr(GPtrArray) protocols = NULL;

			if (!fu_binder_daemon_authorize(m_daemon,
							"org.freedesktop.fwupd.get-protocols",
							&error)) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			protocols = fu_engine_get_protocols(engine);
			for (size_t i = 0; i < protocols->len; i++) {
				const gchar *protocol =
				    (const gchar *)g_ptr_array_index(protocols, i);
				_aidl_return->push_back(protocol);
			}
			return ::ndk::ScopedAStatus::ok();
		});
	}

	::ndk::ScopedAStatus
	setFeatureFlags(int64_t in_flags) override
	{
		return run_on_main_thread([&]() -> ::ndk::ScopedAStatus {
			fu_binder_daemon_set_feature_flags(m_daemon, (FwupdFeatureFlags)in_flags);
			return ::ndk::ScopedAStatus::ok();
		});
	}

	::ndk::ScopedAStatus
	getHistory(std::vector<aidl_fwupd::FwupdDevice> *_aidl_return) override
	{
		return run_on_main_thread([&]() -> ::ndk::ScopedAStatus {
			FuEngine *engine = fu_daemon_get_engine(FU_DAEMON(m_daemon));
			g_autoptr(GError) error = NULL;
			g_autoptr(GPtrArray) devices = NULL;

			if (!fu_binder_daemon_authorize(m_daemon,
							"org.freedesktop.fwupd.get-history",
							&error)) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			devices = fu_engine_get_history(engine, &error);
			if (devices == NULL) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			for (size_t i = 0; i < devices->len; i++) {
				FwupdDevice *device = FWUPD_DEVICE(g_ptr_array_index(devices, i));
				_aidl_return->push_back(fu_binder_device_to_aidl(device));
			}
			return ::ndk::ScopedAStatus::ok();
		});
	}

	::ndk::ScopedAStatus
	getProperties(aidl_fwupd::FwupdProperties *_aidl_return) override
	{
		return run_on_main_thread([&]() -> ::ndk::ScopedAStatus {
			g_autoptr(GError) error = NULL;
			if (!fu_binder_daemon_authorize(m_daemon,
							"org.freedesktop.fwupd.get-properties",
							&error)) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			*_aidl_return = FwupdProperties_to_AIDL(m_daemon);
			return ::ndk::ScopedAStatus::ok();
		});
	}

	::ndk::ScopedAStatus
	updateMetadata(const aidl_fwupd::FwupdMetadata &in_metadata) override
	{
		return run_on_main_thread([&]() -> ::ndk::ScopedAStatus {
			g_autoptr(GError) error = NULL;
			g_autoptr(FwupdUnixInputStream) stream = NULL;
			g_autoptr(FwupdUnixInputStream) stream_sig = NULL;

			/* the ScopedFileDescriptor owns the fds */
			stream =
			    fwupd_unix_input_stream_new(in_metadata.dataFd.get(), FALSE, &error);
			if (stream == NULL) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			stream_sig = fwupd_unix_input_stream_new(in_metadata.signatureFd.get(),
								 FALSE,
								 &error);
			if (stream_sig == NULL) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			if (!fu_binder_daemon_update_metadata_bridge(m_daemon,
								     in_metadata.remoteId.c_str(),
								     FWUPD_INPUT_STREAM(stream),
								     FWUPD_INPUT_STREAM(stream_sig),
								     &error)) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			return ::ndk::ScopedAStatus::ok();
		});
	}

	::ndk::ScopedAStatus
	activate(const std::string &in_id) override
	{
		return run_on_main_thread([&]() -> ::ndk::ScopedAStatus {
			g_autoptr(GError) error = NULL;
			if (!fu_binder_daemon_activate_bridge(m_daemon, in_id.c_str(), &error)) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			return ::ndk::ScopedAStatus::ok();
		});
	}

	::ndk::ScopedAStatus
	quit() override
	{
		return run_on_main_thread([&]() -> ::ndk::ScopedAStatus {
			g_autoptr(GError) error = NULL;
			if (!fu_binder_daemon_quit_bridge(m_daemon, &error)) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			return ::ndk::ScopedAStatus::ok();
		});
	}

	::ndk::ScopedAStatus
	unlock(const std::string &in_id) override
	{
		return run_on_main_thread([&]() -> ::ndk::ScopedAStatus {
			g_autoptr(GError) error = NULL;
			if (!fu_binder_daemon_unlock_bridge(m_daemon, in_id.c_str(), &error)) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			return ::ndk::ScopedAStatus::ok();
		});
	}

	::ndk::ScopedAStatus
	verify(const std::string &in_id) override
	{
		return run_on_main_thread([&]() -> ::ndk::ScopedAStatus {
			g_autoptr(GError) error = NULL;
			if (!fu_binder_daemon_verify_bridge(m_daemon, in_id.c_str(), &error)) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			return ::ndk::ScopedAStatus::ok();
		});
	}

	::ndk::ScopedAStatus
	verifyUpdate(const std::string &in_id) override
	{
		return run_on_main_thread([&]() -> ::ndk::ScopedAStatus {
			g_autoptr(GError) error = NULL;
			if (!fu_binder_daemon_verify_update_bridge(m_daemon,
								   in_id.c_str(),
								   &error)) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			return ::ndk::ScopedAStatus::ok();
		});
	}

	::ndk::ScopedAStatus
	modifyRemote(const std::string &in_remoteId,
		     const std::string &in_key,
		     const std::string &in_value) override
	{
		return run_on_main_thread([&]() -> ::ndk::ScopedAStatus {
			g_autoptr(GError) error = NULL;
			if (!fu_binder_daemon_modify_remote_bridge(m_daemon,
								   in_remoteId.c_str(),
								   in_key.c_str(),
								   in_value.c_str(),
								   &error)) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			return ::ndk::ScopedAStatus::ok();
		});
	}

	::ndk::ScopedAStatus
	cleanRemote(const std::string &in_remoteId) override
	{
		return run_on_main_thread([&]() -> ::ndk::ScopedAStatus {
			g_autoptr(GError) error = NULL;
			if (!fu_binder_daemon_clean_remote_bridge(m_daemon,
								  in_remoteId.c_str(),
								  &error)) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			return ::ndk::ScopedAStatus::ok();
		});
	}

	::ndk::ScopedAStatus
	modifyDevice(const std::string &in_deviceId,
		     const std::string &in_key,
		     const std::string &in_value) override
	{
		return run_on_main_thread([&]() -> ::ndk::ScopedAStatus {
			g_autoptr(GError) error = NULL;
			if (!fu_binder_daemon_modify_device_bridge(m_daemon,
								   in_deviceId.c_str(),
								   in_key.c_str(),
								   in_value.c_str(),
								   &error)) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			return ::ndk::ScopedAStatus::ok();
		});
	}

	::ndk::ScopedAStatus
	modifyConfig(const std::string &in_section,
		     const std::string &in_key,
		     const std::string &in_value) override
	{
		return run_on_main_thread([&]() -> ::ndk::ScopedAStatus {
			g_autoptr(GError) error = NULL;
			if (!fu_binder_daemon_modify_config_bridge(m_daemon,
								   in_section.c_str(),
								   in_key.c_str(),
								   in_value.c_str(),
								   &error)) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			return ::ndk::ScopedAStatus::ok();
		});
	}

	::ndk::ScopedAStatus
	resetConfig(const std::string &in_section) override
	{
		return run_on_main_thread([&]() -> ::ndk::ScopedAStatus {
			g_autoptr(GError) error = NULL;
			if (!fu_binder_daemon_reset_config_bridge(m_daemon,
								  in_section.c_str(),
								  &error)) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			return ::ndk::ScopedAStatus::ok();
		});
	}

	::ndk::ScopedAStatus
	clearResults(const std::string &in_deviceId) override
	{
		return run_on_main_thread([&]() -> ::ndk::ScopedAStatus {
			g_autoptr(GError) error = NULL;
			if (!fu_binder_daemon_clear_results_bridge(m_daemon,
								   in_deviceId.c_str(),
								   &error)) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			return ::ndk::ScopedAStatus::ok();
		});
	}

	::ndk::ScopedAStatus
	getDetails(const ::ndk::ScopedFileDescriptor &in_fd,
		   std::vector<aidl_fwupd::FwupdDevice> *_aidl_return) override
	{
		return run_on_main_thread([&]() -> ::ndk::ScopedAStatus {
			FuEngine *engine = fu_daemon_get_engine(FU_DAEMON(m_daemon));
			g_autoptr(FuEngineRequest) request =
			    fu_binder_daemon_create_request(m_daemon);
			g_autoptr(FwupdUnixInputStream) stream = NULL;
			g_autoptr(GError) error = NULL;
			g_autoptr(GPtrArray) details = NULL;

			if (!fu_binder_daemon_authorize(m_daemon,
							"org.freedesktop.fwupd.get-details",
							&error)) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}

			int fd = in_fd.get();
			if (fd < 0) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    FWUPD_ERROR_INVALID_FILE,
				    "invalid file descriptor received");
			}

			/* the ScopedFileDescriptor owns the fd */
			stream = fwupd_unix_input_stream_new(fd, FALSE, &error);
			if (stream == NULL) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			details = fu_engine_get_details(engine,
							request,
							FWUPD_INPUT_STREAM(stream),
							&error);
			if (details == NULL) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			for (guint i = 0; i < details->len; i++) {
				FwupdDevice *device = FWUPD_DEVICE(g_ptr_array_index(details, i));
				_aidl_return->push_back(fu_binder_device_to_aidl(device));
			}
			return ::ndk::ScopedAStatus::ok();
		});
	}

	::ndk::ScopedAStatus
	getReportMetadata(std::vector<aidl_fwupd::FwupdKeyValue> *_aidl_return) override
	{
		return run_on_main_thread([&]() -> ::ndk::ScopedAStatus {
			FuEngine *engine = fu_daemon_get_engine(FU_DAEMON(m_daemon));
			g_autoptr(GError) error = NULL;
			g_autoptr(GHashTable) metadata = NULL; /* str:str */
			GHashTableIter iter;
			gpointer key, value;

			if (!fu_binder_daemon_authorize(m_daemon,
							"org.freedesktop.fwupd.get-report-metadata",
							&error)) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			metadata = fu_engine_get_report_metadata(engine, &error);
			if (metadata == NULL) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			g_hash_table_iter_init(&iter, metadata);
			while (g_hash_table_iter_next(&iter, &key, &value)) {
				aidl_fwupd::FwupdKeyValue kv;
				kv.key = std::string((const gchar *)key);
				kv.value = std::string((const gchar *)value);
				_aidl_return->push_back(kv);
			}
			return ::ndk::ScopedAStatus::ok();
		});
	}

	::ndk::ScopedAStatus
	getBiosSettings(std::vector<aidl_fwupd::FwupdBiosSetting> *_aidl_return) override
	{
		return run_on_main_thread([&]() -> ::ndk::ScopedAStatus {
			FuEngine *engine = fu_daemon_get_engine(FU_DAEMON(m_daemon));
			FuContext *ctx = fu_engine_get_context(engine);
			g_autoptr(GError) error = NULL;
			g_autoptr(GPtrArray) items = NULL;

			if (!fu_binder_daemon_authorize(m_daemon,
							"org.freedesktop.fwupd.get-bios-settings",
							&error)) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			items = fu_context_get_bios_settings(ctx);
			for (guint i = 0; i < items->len; i++) {
				FwupdBiosSetting *setting =
				    FWUPD_BIOS_SETTING(g_ptr_array_index(items, i));
				_aidl_return->push_back(fu_binder_bios_setting_to_aidl(setting));
			}
			return ::ndk::ScopedAStatus::ok();
		});
	}

	::ndk::ScopedAStatus
	setBiosSettings(const std::vector<aidl_fwupd::FwupdKeyValue> &in_settings) override
	{
		return run_on_main_thread([&]() -> ::ndk::ScopedAStatus {
			g_autoptr(GError) error = NULL;
			g_autoptr(GHashTable) settings =
			    g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);

			for (const auto &kv : in_settings) {
				if (!kv.key.has_value())
					continue;
				g_hash_table_insert(
				    settings,
				    g_strdup(kv.key.value().c_str()),
				    g_strdup(kv.value.has_value() ? kv.value.value().c_str() : ""));
			}
			if (!fu_binder_daemon_set_bios_settings_bridge(m_daemon,
								       settings,
								       &error)) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			return ::ndk::ScopedAStatus::ok();
		});
	}

	::ndk::ScopedAStatus
	getHostSecurityAttrs(std::vector<aidl_fwupd::FwupdSecurityAttr> *_aidl_return) override
	{
		return run_on_main_thread([&]() -> ::ndk::ScopedAStatus {
			g_autoptr(GError) error = NULL;
			if (!fu_binder_daemon_authorize(
				m_daemon,
				"org.freedesktop.fwupd.get-host-security-attrs",
				&error)) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			FuEngine *engine = fu_daemon_get_engine(FU_DAEMON(m_daemon));
			g_autoptr(FuSecurityAttrs) attrs =
			    fu_engine_get_host_security_attrs(engine);
			g_autoptr(GPtrArray) items = fu_security_attrs_get_all(attrs, NULL);

			for (guint i = 0; i < items->len; i++) {
				FwupdSecurityAttr *attr =
				    FWUPD_SECURITY_ATTR(g_ptr_array_index(items, i));
				_aidl_return->push_back(fu_binder_security_attr_to_aidl(attr));
			}
			return ::ndk::ScopedAStatus::ok();
		});
	}

	::ndk::ScopedAStatus
	getHostSecurityEvents(int32_t in_limit,
			      std::vector<aidl_fwupd::FwupdSecurityAttr> *_aidl_return) override
	{
		return run_on_main_thread([&]() -> ::ndk::ScopedAStatus {
			g_autoptr(GError) error = NULL;
			if (!fu_binder_daemon_authorize(
				m_daemon,
				"org.freedesktop.fwupd.get-host-security-events",
				&error)) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			FuEngine *engine = fu_daemon_get_engine(FU_DAEMON(m_daemon));
			g_autoptr(FuSecurityAttrs) attrs = NULL;
			g_autoptr(GPtrArray) items = NULL;

			attrs = fu_engine_get_host_security_events(engine, (guint)in_limit, &error);
			if (attrs == NULL) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			items = fu_security_attrs_get_all(attrs, NULL);
			for (guint i = 0; i < items->len; i++) {
				FwupdSecurityAttr *attr =
				    FWUPD_SECURITY_ATTR(g_ptr_array_index(items, i));
				_aidl_return->push_back(fu_binder_security_attr_to_aidl(attr));
			}
			return ::ndk::ScopedAStatus::ok();
		});
	}

	::ndk::ScopedAStatus
	selfSign(const std::string &in_data, int64_t in_flags, std::string *_aidl_return) override
	{
		return run_on_main_thread([&]() -> ::ndk::ScopedAStatus {
			g_autoptr(GError) error = NULL;
			g_autofree gchar *sig = NULL;

			sig = fu_binder_daemon_self_sign_bridge(m_daemon,
								in_data.c_str(),
								(guint64)in_flags,
								&error);
			if (sig == NULL) {
				return ::ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(
				    error->code,
				    error->message);
			}
			*_aidl_return = sig;
			return ::ndk::ScopedAStatus::ok();
		});
	}
};

/* the bridge instance is owned by the daemon object via qdata */
static std::shared_ptr<FwupdBinderBridge>
fu_binder_bridge_get(FuBinderDaemon *self)
{
	auto *ptr = static_cast<std::shared_ptr<FwupdBinderBridge> *>(
	    g_object_get_data(G_OBJECT(self), FU_BINDER_BRIDGE_QDATA_KEY));
	return ptr != nullptr ? *ptr : nullptr;
}

gboolean
fu_binder_daemon_setup_aidl_service(FuBinderDaemon *daemon, GError **error)
{
	auto bridge = fu_binder_bridge_get(daemon);
	if (bridge == nullptr) {
		bridge = ::ndk::SharedRefBase::make<FwupdBinderBridge>(daemon);
		g_object_set_data_full(
		    G_OBJECT(daemon),
		    FU_BINDER_BRIDGE_QDATA_KEY,
		    new std::shared_ptr<FwupdBinderBridge>(bridge),
		    [](gpointer p) {
			    delete static_cast<std::shared_ptr<FwupdBinderBridge> *>(p);
		    });
	}

	binder_status_t rc = AServiceManager_addService(bridge->asBinder().get(),
							"org.freedesktop.fwupd.IFwupd/default");
	if (rc != STATUS_OK) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INTERNAL,
			    "failed to register binder service: %d",
			    (int)rc);
		return FALSE;
	}

	/* success */
	return TRUE;
}

void
fu_binder_bridge_shutdown(FuBinderDaemon *self)
{
	g_return_if_fail(FU_IS_BINDER_DAEMON(self));
	auto bridge = fu_binder_bridge_get(self);
	if (bridge != nullptr)
		bridge->shutdown();
}

void
fu_binder_bridge_emit_device_added(FuBinderDaemon *self, FwupdDevice *device)
{
	g_return_if_fail(FU_IS_BINDER_DAEMON(self));
	g_return_if_fail(FWUPD_IS_DEVICE(device));
	auto bridge = fu_binder_bridge_get(self);
	if (bridge != nullptr)
		bridge->emit_device_added(device);
}

void
fu_binder_bridge_emit_device_removed(FuBinderDaemon *self, FwupdDevice *device)
{
	g_return_if_fail(FU_IS_BINDER_DAEMON(self));
	g_return_if_fail(FWUPD_IS_DEVICE(device));
	auto bridge = fu_binder_bridge_get(self);
	if (bridge != nullptr)
		bridge->emit_device_removed(device);
}

void
fu_binder_bridge_emit_device_changed(FuBinderDaemon *self, FwupdDevice *device)
{
	g_return_if_fail(FU_IS_BINDER_DAEMON(self));
	g_return_if_fail(FWUPD_IS_DEVICE(device));
	auto bridge = fu_binder_bridge_get(self);
	if (bridge != nullptr)
		bridge->emit_device_changed(device);
}

void
fu_binder_bridge_emit_device_request(FuBinderDaemon *self, FwupdRequest *request)
{
	g_return_if_fail(FU_IS_BINDER_DAEMON(self));
	g_return_if_fail(FWUPD_IS_REQUEST(request));
	auto bridge = fu_binder_bridge_get(self);
	if (bridge != nullptr)
		bridge->emit_device_request(request);
}

void
fu_binder_bridge_emit_changed(FuBinderDaemon *self)
{
	g_return_if_fail(FU_IS_BINDER_DAEMON(self));
	auto bridge = fu_binder_bridge_get(self);
	if (bridge != nullptr)
		bridge->emit_changed();
}
