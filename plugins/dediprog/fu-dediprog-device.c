/*
 * Copyright 2026 Mario Limonciello <mario.limonciello@amd.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-dediprog-cfi-device.h"
#include "fu-dediprog-device.h"
#include "fu-dediprog-struct.h"

struct _FuDediprogDevice {
	FuUsbDevice parent_instance;
	FuDediprogVcc vcc;
};

G_DEFINE_TYPE(FuDediprogDevice, fu_dediprog_device, FU_TYPE_USB_DEVICE)

#define FU_DEDIPROG_DEVICE_TIMEOUT     30000 /* ms */
#define FU_DEDIPROG_DEVICE_EP_BULK_OUT 0x01
#define FU_DEDIPROG_DEVICE_EP_BULK_IN  0x82
#define FU_DEDIPROG_DEVICE_BULK_SZ     0x200
#define FU_DEDIPROG_DEVICE_PROGINFO_SZ 32

/* firmware older than this uses the legacy request layout, which is not supported */
#define FU_DEDIPROG_DEVICE_FIRMWARE_MIN "6.9.0"

static gboolean
fu_dediprog_device_ctrl(FuDediprogDevice *self,
			FuUsbDirection direction,
			FuDediprogCmd cmd,
			guint16 value,
			guint8 *buf,
			gsize bufsz,
			GError **error)
{
	gsize actual_length = 0;

	if (!fu_usb_device_control_transfer(FU_USB_DEVICE(self),
					    direction,
					    FU_USB_REQUEST_TYPE_VENDOR,
					    FU_USB_RECIPIENT_ENDPOINT,
					    cmd,
					    value,
					    0x0,
					    buf,
					    bufsz,
					    &actual_length,
					    FU_DEDIPROG_DEVICE_TIMEOUT,
					    error))
		return FALSE;

	/* a short transfer would leave the remainder of the buffer unset */
	if (actual_length != bufsz) {
		g_set_error(error,
			    FWUPD_ERROR,
			    direction == FU_USB_DIRECTION_DEVICE_TO_HOST ? FWUPD_ERROR_READ
									 : FWUPD_ERROR_WRITE,
			    "only transferred 0x%x of 0x%x bytes",
			    (guint)actual_length,
			    (guint)bufsz);
		return FALSE;
	}
	return TRUE;
}

static gboolean
fu_dediprog_device_ctrl_out(FuDediprogDevice *self,
			    FuDediprogCmd cmd,
			    guint16 value,
			    guint8 *buf,
			    gsize bufsz,
			    GError **error)
{
	return fu_dediprog_device_ctrl(self,
				       FU_USB_DIRECTION_HOST_TO_DEVICE,
				       cmd,
				       value,
				       buf,
				       bufsz,
				       error);
}

static gboolean
fu_dediprog_device_ctrl_in(FuDediprogDevice *self,
			   FuDediprogCmd cmd,
			   guint16 value,
			   guint8 *buf,
			   gsize bufsz,
			   GError **error)
{
	return fu_dediprog_device_ctrl(self,
				       FU_USB_DIRECTION_DEVICE_TO_HOST,
				       cmd,
				       value,
				       buf,
				       bufsz,
				       error);
}

/* the programmer asserts CS itself, so this is a complete SPI transaction */
gboolean
fu_dediprog_device_transceive(FuDediprogDevice *self,
			      const guint8 *outbuf,
			      gsize outbufsz,
			      guint8 *inbuf,
			      gsize inbufsz,
			      GError **error)
{
	g_autofree guint8 *outbuf_mut = g_memdup2(outbuf, outbufsz);

	fu_dump_raw(G_LOG_DOMAIN, "SPIwrite", outbuf, outbufsz);
	if (!fu_dediprog_device_ctrl_out(self,
					 FU_DEDIPROG_CMD_TRANSCEIVE,
					 inbufsz > 0 ? 0x1 : 0x0, /* result in */
					 outbuf_mut,
					 outbufsz,
					 error)) {
		g_prefix_error_literal(error, "failed to send SPI command: ");
		return FALSE;
	}
	if (inbufsz > 0) {
		if (!fu_dediprog_device_ctrl_in(self,
						FU_DEDIPROG_CMD_TRANSCEIVE,
						0x1,
						inbuf,
						inbufsz,
						error)) {
			g_prefix_error_literal(error, "failed to get SPI result: ");
			return FALSE;
		}
		fu_dump_raw(G_LOG_DOMAIN, "SPIread", inbuf, inbufsz);
	}
	return TRUE;
}

gboolean
fu_dediprog_device_set_vcc(FuDediprogDevice *self, FuDediprogVcc vcc, GError **error)
{
	if (!fu_dediprog_device_ctrl_out(self, FU_DEDIPROG_CMD_SET_VCC, vcc, NULL, 0x0, error)) {
		g_prefix_error_literal(error, "failed to set VCC: ");
		return FALSE;
	}
	self->vcc = vcc;
	fu_device_sleep(FU_DEVICE(self), 200);
	return TRUE;
}

static gboolean
fu_dediprog_device_set_4byte_mode(FuDediprogDevice *self, gboolean enable, GError **error)
{
	guint8 opcode = enable ? FU_DEDIPROG_SPI_CMD_ENTER4_ADDR : FU_DEDIPROG_SPI_CMD_EXIT4_ADDR;
	return fu_dediprog_device_transceive(self, &opcode, sizeof(opcode), NULL, 0, error);
}

/* the programmer cannot cross a 16MiB boundary in a single bulk request */
static gsize
fu_dediprog_device_segment_sz(guint64 addr, gsize remaining)
{
	guint64 boundary =
	    ((addr / FU_DEDIPROG_DEVICE_SEGMENT_SZ) + 1) * FU_DEDIPROG_DEVICE_SEGMENT_SZ;
	return MIN(remaining, boundary - addr);
}

static gboolean
fu_dediprog_device_bulk_read_segment(FuDediprogDevice *self,
				     guint32 addr,
				     gsize npages,
				     gboolean addr_4byte,
				     GByteArray *buf,
				     FuProgress *progress,
				     GError **error)
{
	g_autoptr(FuStructDediprogReadReq) st = fu_struct_dediprog_read_req_new();

	/* length in 512 byte pages, mode, command, then the start address and format */
	fu_struct_dediprog_read_req_set_npages(st, npages);
	fu_struct_dediprog_read_req_set_mode(st,
					     addr_4byte ? FU_DEDIPROG_READ_MODE_FAST_READ4_ADDR
							: FU_DEDIPROG_READ_MODE_FAST_READ);
	fu_struct_dediprog_read_req_set_cmd(st,
					    addr_4byte ? FU_DEDIPROG_SPI_CMD_FAST_READ4_ADDR
						       : FU_DEDIPROG_SPI_CMD_DEFAULT);
	fu_struct_dediprog_read_req_set_addr(st, addr);
	fu_struct_dediprog_read_req_set_addr_len(st, addr_4byte ? 4 : 3);
	if (!fu_dediprog_device_ctrl_out(self,
					 FU_DEDIPROG_CMD_READ,
					 0x0,
					 st->buf->data,
					 st->buf->len,
					 error)) {
		g_prefix_error_literal(error, "failed to start bulk read: ");
		return FALSE;
	}
	for (gsize i = 0; i < npages; i++) {
		guint8 page[FU_DEDIPROG_DEVICE_BULK_SZ] = {0x0};
		gsize actual_length = 0;

		if (!fu_usb_device_bulk_transfer(FU_USB_DEVICE(self),
						 FU_DEDIPROG_DEVICE_EP_BULK_IN,
						 page,
						 sizeof(page),
						 &actual_length,
						 FU_DEDIPROG_DEVICE_TIMEOUT,
						 error)) {
			g_prefix_error(error, "failed to read page 0x%x: ", (guint)i);
			return FALSE;
		}
		if (actual_length != sizeof(page)) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_READ,
				    "only read 0x%x of 0x%x",
				    (guint)actual_length,
				    (guint)sizeof(page));
			return FALSE;
		}
		g_byte_array_append(buf, page, sizeof(page));
		fu_progress_step_done(progress);
	}
	return TRUE;
}

GBytes *
fu_dediprog_device_bulk_read(FuDediprogDevice *self,
			     gsize sz,
			     gboolean addr_4byte,
			     FuProgress *progress,
			     GError **error)
{
	gsize npages_total = (sz + FU_DEDIPROG_DEVICE_BULK_SZ - 1) / FU_DEDIPROG_DEVICE_BULK_SZ;
	guint64 addr = 0;
	g_autoptr(GByteArray) buf = g_byte_array_new();

	if (sz == 0 || (!addr_4byte && sz > FU_DEDIPROG_DEVICE_SEGMENT_SZ) || sz > G_MAXUINT32) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "cannot read 0x%x bytes using %u-byte addressing",
			    (guint)sz,
			    addr_4byte ? 4u : 3u);
		return NULL;
	}
	if (addr_4byte && !fu_dediprog_device_set_4byte_mode(self, TRUE, error))
		return NULL;

	fu_progress_set_id(progress, G_STRLOC);
	fu_progress_set_steps(progress, npages_total);
	while (addr < npages_total * FU_DEDIPROG_DEVICE_BULK_SZ) {
		gsize seg = fu_dediprog_device_segment_sz(
		    addr,
		    (npages_total * FU_DEDIPROG_DEVICE_BULK_SZ) - addr);
		if (!fu_dediprog_device_bulk_read_segment(self,
							  addr,
							  seg / FU_DEDIPROG_DEVICE_BULK_SZ,
							  addr_4byte,
							  buf,
							  progress,
							  error))
			return NULL;
		addr += seg;
	}
	if (addr_4byte && !fu_dediprog_device_set_4byte_mode(self, FALSE, error))
		return NULL;

	/* the last page may be partial */
	g_byte_array_set_size(buf, sz);
	return g_bytes_new(buf->data, buf->len);
}

gboolean
fu_dediprog_device_bulk_write(FuDediprogDevice *self,
			      GBytes *blob,
			      gboolean addr_4byte,
			      guint32 page_size,
			      FuProgress *progress,
			      GError **error)
{
	gsize sz = g_bytes_get_size(blob);
	guint64 addr = 0;
	g_autoptr(FuChunkArray) pages = NULL;
	guint page_idx = 0;

	/* the caller has checked the image, but the request is built from these */
	if (page_size != FU_DEDIPROG_DEVICE_PAGE_SZ || sz == 0 || sz % page_size != 0 ||
	    (!addr_4byte && sz > FU_DEDIPROG_DEVICE_SEGMENT_SZ) || sz > G_MAXUINT32) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "cannot write 0x%x bytes using page size 0x%x",
			    (guint)sz,
			    (guint)page_size);
		return FALSE;
	}
	pages = fu_chunk_array_new_from_bytes(blob,
					      FU_CHUNK_ADDR_OFFSET_NONE,
					      FU_CHUNK_PAGESZ_NONE,
					      page_size,
					      error);
	if (pages == NULL)
		return FALSE;
	if (addr_4byte && !fu_dediprog_device_set_4byte_mode(self, TRUE, error))
		return FALSE;

	fu_progress_set_id(progress, G_STRLOC);
	fu_progress_set_steps(progress, fu_chunk_array_length(pages));
	while (addr < sz) {
		gsize seg = fu_dediprog_device_segment_sz(addr, sz - addr);
		g_autoptr(FuStructDediprogWriteReq) st = fu_struct_dediprog_write_req_new();

		/* length in pages, mode, command, start address, page size and address width */
		fu_struct_dediprog_write_req_set_npages(st, seg / page_size);
		fu_struct_dediprog_write_req_set_mode(
		    st,
		    addr_4byte ? FU_DEDIPROG_WRITE_MODE_PAGE_PROGRAM4_ADDR256
			       : FU_DEDIPROG_WRITE_MODE_PAGE_PROGRAM);
		fu_struct_dediprog_write_req_set_cmd(st,
						     addr_4byte
							 ? FU_DEDIPROG_SPI_CMD_PAGE_PROGRAM4_ADDR
							 : FU_DEDIPROG_SPI_CMD_DEFAULT);
		fu_struct_dediprog_write_req_set_addr(st, addr);
		fu_struct_dediprog_write_req_set_page_size(st, page_size);
		fu_struct_dediprog_write_req_set_addr_len(st, addr_4byte ? 4 : 3);
		if (!fu_dediprog_device_ctrl_out(self,
						 FU_DEDIPROG_CMD_WRITE,
						 0x0,
						 st->buf->data,
						 st->buf->len,
						 error)) {
			g_prefix_error_literal(error, "failed to start bulk write: ");
			return FALSE;
		}

		/* the programmer always takes a 512 byte bulk packet, padded with 0xFF */
		for (gsize i = 0; i < seg / page_size; i++, page_idx++) {
			g_autoptr(FuChunk) chk = NULL;
			guint8 packet[FU_DEDIPROG_DEVICE_BULK_SZ] = {0x0};
			gsize actual_length = 0;

			chk = fu_chunk_array_index(pages, page_idx, error);
			if (chk == NULL)
				return FALSE;
			memset(packet, 0xFF, sizeof(packet));
			if (!fu_memcpy_safe(packet,
					    sizeof(packet),
					    0x0,
					    fu_chunk_get_data(chk),
					    fu_chunk_get_data_sz(chk),
					    0x0,
					    fu_chunk_get_data_sz(chk),
					    error))
				return FALSE;
			if (!fu_usb_device_bulk_transfer(FU_USB_DEVICE(self),
							 FU_DEDIPROG_DEVICE_EP_BULK_OUT,
							 packet,
							 sizeof(packet),
							 &actual_length,
							 FU_DEDIPROG_DEVICE_TIMEOUT,
							 error)) {
				g_prefix_error(error, "failed to write page 0x%x: ", page_idx);
				return FALSE;
			}
			if (actual_length != sizeof(packet)) {
				g_set_error(error,
					    FWUPD_ERROR,
					    FWUPD_ERROR_WRITE,
					    "only wrote 0x%x of 0x%x",
					    (guint)actual_length,
					    (guint)sizeof(packet));
				return FALSE;
			}
			fu_progress_step_done(progress);
		}
		addr += seg;
	}
	if (addr_4byte && !fu_dediprog_device_set_4byte_mode(self, FALSE, error))
		return FALSE;
	return TRUE;
}

static gboolean
fu_dediprog_device_probe(FuDevice *device, GError **error)
{
	g_autoptr(FuDediprogCfiDevice) cfi_device = NULL;

	cfi_device = g_object_new(FU_TYPE_DEDIPROG_CFI_DEVICE,
				  "context",
				  fu_device_get_context(device),
				  "proxy",
				  device,
				  "logical-id",
				  "SPI",
				  NULL);
	fu_device_add_child(device, FU_DEVICE(cfi_device));
	return TRUE;
}

/* e.g. "V:7.3.08 HW:2.3", where the components are zero-padded decimals; the hardware
 * revision is ignored */
static gboolean
fu_dediprog_device_parse_version(FuDediprogDevice *self, const gchar *str, GError **error)
{
	g_auto(GStrv) words = g_strsplit(str, " ", -1);
	g_auto(GStrv) parts = NULL;
	guint64 val[3] = {0};
	g_autofree gchar *ver = NULL;

	if (!g_str_has_prefix(words[0], "V:")) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "invalid version %s",
			    str);
		return FALSE;
	}
	parts = g_strsplit(words[0] + 2, ".", -1);
	if (g_strv_length(parts) != G_N_ELEMENTS(val)) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "invalid version %s",
			    str);
		return FALSE;
	}
	for (guint i = 0; i < G_N_ELEMENTS(val); i++) {
		if (!fu_strtoull(parts[i], &val[i], 0, G_MAXUINT16, FU_INTEGER_BASE_10, error))
			return FALSE;
	}
	ver = g_strdup_printf("%u.%u.%u", (guint)val[0], (guint)val[1], (guint)val[2]);
	fu_device_set_version_format(FU_DEVICE(self), FWUPD_VERSION_FORMAT_TRIPLET);
	fu_device_set_version(FU_DEVICE(self), ver);
	return TRUE;
}

static gboolean
fu_dediprog_device_setup(FuDevice *device, GError **error)
{
	FuDediprogDevice *self = FU_DEDIPROG_DEVICE(device);
	guint8 proginfo[FU_DEDIPROG_DEVICE_PROGINFO_SZ] = {0x0};
	guint8 appli = 0x0;
	g_autofree gchar *board = NULL;
	g_autofree gchar *version = NULL;

	/* FuUsbDevice->setup */
	if (!FU_DEVICE_CLASS(fu_dediprog_device_parent_class)->setup(device, error))
		return FALSE;

	/* start the application firmware, which is vendor request to the "other" recipient */
	if (!fu_usb_device_control_transfer(FU_USB_DEVICE(self),
					    FU_USB_DIRECTION_DEVICE_TO_HOST,
					    FU_USB_REQUEST_TYPE_VENDOR,
					    FU_USB_RECIPIENT_OTHER,
					    FU_DEDIPROG_CMD_START_APPLI,
					    0x0,
					    0x0,
					    &appli,
					    sizeof(appli),
					    NULL,
					    FU_DEDIPROG_DEVICE_TIMEOUT,
					    error)) {
		g_prefix_error_literal(error, "failed to start application: ");
		return FALSE;
	}

	/* 8 bytes of board type, then the version as "V:x.y.z" */
	if (!fu_dediprog_device_ctrl_in(self,
					FU_DEDIPROG_CMD_PROG_INFO,
					0x0,
					proginfo,
					sizeof(proginfo),
					error)) {
		g_prefix_error_literal(error, "failed to get programmer info: ");
		return FALSE;
	}
	board = fu_memstrsafe(proginfo, sizeof(proginfo), 0x0, 8, error);
	if (board == NULL)
		return FALSE;
	version = fu_memstrsafe(proginfo, sizeof(proginfo), 8, sizeof(proginfo) - 8, error);
	if (version == NULL)
		return FALSE;
	if (!g_str_has_prefix(board, "SF600") || !g_str_has_prefix(version, "V:")) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "unsupported programmer %s %s",
			    board,
			    version);
		return FALSE;
	}
	fu_device_set_name(device, board);
	if (!fu_dediprog_device_parse_version(self, version, error))
		return FALSE;
	if (fu_version_compare(fu_device_get_version(device),
			       FU_DEDIPROG_DEVICE_FIRMWARE_MIN,
			       FWUPD_VERSION_FORMAT_TRIPLET) < 0) {
		g_autofree gchar *msg =
		    g_strdup_printf("programmer firmware %s is too old, requires %s",
				    fu_device_get_version(device),
				    FU_DEDIPROG_DEVICE_FIRMWARE_MIN);
		fu_device_inhibit(device, FU_DEDIPROG_DEVICE_INHIBIT_FIRMWARE_OLD, msg);
	}
	return TRUE;
}

static gboolean
fu_dediprog_device_open(FuDevice *device, GError **error)
{
	FuDediprogDevice *self = FU_DEDIPROG_DEVICE(device);

	/* FuUsbDevice->open */
	if (!FU_DEVICE_CLASS(fu_dediprog_device_parent_class)->open(device, error))
		return FALSE;

	/* power the target at the last known-good voltage, defaulting to the lowest */
	if (!fu_dediprog_device_set_vcc(self, self->vcc, error))
		return FALSE;
	return TRUE;
}

static gboolean
fu_dediprog_device_close(FuDevice *device, GError **error)
{
	FuDediprogDevice *self = FU_DEDIPROG_DEVICE(device);
	g_autoptr(GError) error_poweroff = NULL;
	g_autoptr(GError) error_release = NULL;

	/* do not leave the target powered, but always release the device */
	if (!fu_dediprog_device_ctrl_out(self,
					 FU_DEDIPROG_CMD_SET_VCC,
					 FU_DEDIPROG_VCC_POWER_OFF,
					 NULL,
					 0x0,
					 &error_poweroff))
		g_prefix_error_literal(&error_poweroff, "failed to power off target: ");
	if (!FU_DEVICE_CLASS(fu_dediprog_device_parent_class)->close(device, &error_release)) {
		if (error_poweroff != NULL)
			g_warning("%s", error_poweroff->message);
		g_propagate_error(error, g_steal_pointer(&error_release));
		return FALSE;
	}
	if (error_poweroff != NULL) {
		g_propagate_error(error, g_steal_pointer(&error_poweroff));
		return FALSE;
	}
	return TRUE;
}

static void
fu_dediprog_device_to_string(FuDevice *device, guint idt, GString *str)
{
	FuDediprogDevice *self = FU_DEDIPROG_DEVICE(device);
	fwupd_codec_string_append(str, idt, "Vcc", fu_dediprog_vcc_to_string(self->vcc));
}

static void
fu_dediprog_device_init(FuDediprogDevice *self)
{
	fu_usb_device_add_interface(FU_USB_DEVICE(self), 0x0);
	fu_device_set_name(FU_DEVICE(self), "SF600");
	self->vcc = FU_DEDIPROG_VCC_V18;
}

static void
fu_dediprog_device_class_init(FuDediprogDeviceClass *klass)
{
	FuDeviceClass *device_class = FU_DEVICE_CLASS(klass);
	device_class->probe = fu_dediprog_device_probe;
	device_class->setup = fu_dediprog_device_setup;
	device_class->open = fu_dediprog_device_open;
	device_class->close = fu_dediprog_device_close;
	device_class->to_string = fu_dediprog_device_to_string;
}
