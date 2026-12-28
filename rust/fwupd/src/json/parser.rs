/*
 * Copyright 2026 Red Hat
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

use std::collections::HashMap;
use std::io::Read;
use std::num::NonZeroUsize;
use std::sync::{Arc, Mutex};

use super::array::JsonArray;
use super::error::JsonError;
use super::node::JsonNode;
use super::object::JsonObject;
use super::LoadFlags;

/// Maximum consecutive newlines allowed outside a quoted string.
const NEWLINE_MAX: u32 = 5;

/// Maximum whitespace chars per nesting depth level.
const INDENT_MAX: usize = 8;

/// Token types produced by the tokenizer.
#[derive(Debug, Clone, PartialEq, Eq)]
enum Token {
    /// The `null` literal.
    Null,
    /// An unquoted raw value (number, boolean).
    Raw(String),
    /// A quoted string.
    String(String),
    /// `{`
    ObjectStart,
    /// `}`
    ObjectEnd,
    /// `:`
    ObjectDelim,
    /// `[`
    ArrayStart,
    /// `]`
    ArrayEnd,
}

/// Escape sequence being read inside a quoted string.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum EscapeState {
    /// No escape sequence is being read.
    None,
    /// The next byte is the escaped character.
    Char,
    /// The next bytes are the four hex digits of a `\uXXXX` escape.
    Unicode,
    /// A high surrogate has been read; the next byte has to be a backslash.
    LowBackslash,
    /// The next byte has to be the `u` that starts the low surrogate.
    LowUnicode,
}

/// Internal tokenizer state.
struct Helper {
    flags: LoadFlags,
    buf: Vec<u8>,
    buf_len: usize,
    buf_offset: usize,
    /// Byte accumulator. Kept as raw bytes so that multi-byte UTF-8 sequences
    /// pass through unmodified (matching the C parser's byte-level semantics).
    /// Converted to `String` only when a complete token is emitted.
    acc: Vec<u8>,
    max_quoted: usize,
    is_quoted: bool,
    escape: EscapeState,
    /// Hex digits still to read of the `\uXXXX` escape named by `escape`.
    unicode_left: u8,
    /// Value of the hex digits read so far.
    unicode_value: u16,
    /// The high surrogate read first of a surrogate pair; zero when none was.
    high_surrogate: u16,
    line_count: u32,
    newline_count: u32,
    whitespace_count: usize,
    depth: usize,
    string_cache: HashMap<Box<str>, Arc<str>>,
}

impl Helper {
    fn new(max_quoted: usize, flags: LoadFlags) -> Self {
        Self {
            flags,
            buf: vec![0u8; 32 * 1024],
            buf_len: 0,
            buf_offset: usize::MAX,
            acc: Vec::with_capacity(128),
            max_quoted,
            is_quoted: false,
            escape: EscapeState::None,
            unicode_left: 0,
            unicode_value: 0,
            high_surrogate: 0,
            line_count: 1,
            newline_count: 0,
            whitespace_count: 0,
            depth: 0,
            string_cache: HashMap::with_capacity(16),
        }
    }

    /// Returns up to 20 characters of context around the current buffer position.
    fn buffer_context(&self) -> String {
        let start = self.buf_offset.saturating_sub(10).min(self.buf_len);
        let end = (self.buf_offset + 10).min(self.buf_len);
        if start >= self.buf_len {
            return String::new();
        }
        String::from_utf8_lossy(&self.buf[start..end]).into_owned()
    }

    /// Read more data from the reader into the buffer.
    fn read_more_data(&mut self, reader: &mut dyn Read) -> Result<(), JsonError> {
        let n = reader.read(&mut self.buf)?;
        if n == 0 {
            return Err(JsonError::InvalidData(
                "incomplete data from stream".to_owned(),
            ));
        }
        self.buf_len = n;
        self.buf_offset = 0;
        Ok(())
    }

    /// Flush the accumulator into a token, if one is available.
    fn tokenize(&mut self) -> Option<Token> {
        if self.is_quoted {
            // Clone the accumulator, the values are small and this way
            // we can use acc.clear() which keeps the vec capacity and
            // reduces allocations.
            let s = std::str::from_utf8(&self.acc).map_or_else(
                |_| String::from_utf8_lossy(&self.acc).into_owned(),
                std::borrow::ToOwned::to_owned,
            );
            self.acc.clear();
            // If the string contains a null byte, we quietly drop it and anything after.
            // This matches the old C parser behavior which treated all strings as
            // char and thus implicitly truncated after \0.
            let s = s.split('\0').next().unwrap_or(&s);
            return Some(Token::String(String::from(s)));
        }
        if self.acc.is_empty() {
            return None;
        }
        if self.acc.eq_ignore_ascii_case(b"null") {
            self.acc.clear();
            Some(Token::Null)
        } else {
            // Raw values (numbers, booleans) are always ASCII.
            //
            // See comment above regarding arc.clone()
            let s = std::str::from_utf8(&self.acc)
                .map(std::borrow::ToOwned::to_owned)
                .unwrap_or_default();
            self.acc.clear();
            Some(Token::Raw(s))
        }
    }

    /// Process a single byte, potentially producing a token.
    fn process_byte(&mut self, data: u8) -> Result<(Option<Token>, bool), JsonError> {
        // Quotes
        if self.escape == EscapeState::None && data == b'"' {
            if self.is_quoted {
                let token = self.tokenize();
                self.is_quoted = false;
                return Ok((token, true));
            }
            self.is_quoted = true;
            self.newline_count = 0;
            self.whitespace_count = 0;
            return Ok((None, true));
        }

        if self.is_quoted {
            // Escape sequence or plain character
            self.process_escape(data)?;

            self.newline_count = 0;
            self.whitespace_count = 0;
            if self.acc.len() > self.max_quoted {
                return Err(JsonError::InvalidData(format!(
                    "token too long, limit was {}",
                    self.max_quoted
                )));
            }
            return Ok((None, true));
        }

        // Newline
        if data == b'\n' {
            self.line_count += 1;
            // Check before incrementing to match C's post-increment semantics:
            // `if (helper->newlinecnt++ > MAX)` compares the old value.
            if self.newline_count > NEWLINE_MAX {
                return Err(JsonError::InvalidData(format!(
                    "too many newlines, limit was {NEWLINE_MAX}"
                )));
            }
            self.newline_count += 1;
            let token = self.tokenize();
            return Ok((token, true));
        }
        self.newline_count = 0;

        // Comma (split)
        if data == b',' {
            let token = self.tokenize();
            return Ok((token, true));
        }

        // Control tokens
        if matches!(data, b'{' | b'}' | b'[' | b']' | b':') {
            if let Some(token) = self.tokenize() {
                // We produced a token from the accumulator; don't advance so
                // we re-read this control char on the next call.
                return Ok((Some(token), false));
            }
            let ctrl_token = match data {
                b'{' => Token::ObjectStart,
                b'}' => Token::ObjectEnd,
                b'[' => Token::ArrayStart,
                b']' => Token::ArrayEnd,
                b':' => Token::ObjectDelim,
                _ => unreachable!(),
            };
            self.newline_count = 0;
            self.whitespace_count = 0;
            return Ok((Some(ctrl_token), true));
        }

        if (data as char).is_ascii_whitespace() {
            let whitespace_max = INDENT_MAX * (self.depth + 1);
            // Check before incrementing to match C's post-increment semantics:
            // `if (helper->whitespacecnt++ >= max)` compares the old value.
            if self.whitespace_count >= whitespace_max {
                return Err(JsonError::InvalidData(format!(
                    "too much whitespace, limit was {whitespace_max}"
                )));
            }
            self.whitespace_count += 1;
            return Ok((None, true));
        }

        // Control chars
        if (data as char).is_ascii_control() {
            return Err(JsonError::InvalidData(format!(
                "ASCII control character detected 0x{data:x}"
            )));
        }

        // Accumulate
        self.acc.push(data);
        if self.acc.len() > self.max_quoted {
            return Err(JsonError::InvalidData(format!(
                "Token too long, exceeded {} bytes",
                self.max_quoted
            )));
        }
        self.whitespace_count = 0;
        Ok((None, true))
    }

    /// Start reading the four hex digits of a `\uXXXX` escape.
    fn start_unicode(&mut self) {
        self.escape = EscapeState::Unicode;
        self.unicode_left = 4;
        self.unicode_value = 0;
    }

    /// Process one byte of a quoted string: a plain character, or one byte of an escape sequence.
    fn process_escape(&mut self, data: u8) -> Result<(), JsonError> {
        match self.escape {
            EscapeState::None => {
                if data == b'\\' {
                    self.escape = EscapeState::Char;
                } else {
                    self.acc.push(data);
                }
            }
            EscapeState::Char => {
                if data == b'u' {
                    self.start_unicode();
                } else {
                    self.escape = EscapeState::None;
                    let unescaped = unescape_char(data).ok_or_else(|| {
                        JsonError::InvalidData(format!("invalid escape char '{}'", data as char))
                    })?;
                    self.acc.push(unescaped);
                }
            }
            EscapeState::Unicode => {
                let digit = hex_digit_value(data).ok_or_else(|| invalid_unicode_escape(data))?;
                self.unicode_value = (self.unicode_value << 4) | digit;
                self.unicode_left -= 1;
                if self.unicode_left == 0 {
                    self.escape = EscapeState::None;
                    let value = std::mem::take(&mut self.unicode_value);
                    self.push_unicode(value)?;
                }
            }
            EscapeState::LowBackslash | EscapeState::LowUnicode => {
                let expected = match self.escape {
                    EscapeState::LowBackslash => b'\\',
                    _ => b'u',
                };
                if data != expected {
                    return Err(invalid_unicode_escape(data));
                }
                if self.escape == EscapeState::LowBackslash {
                    self.escape = EscapeState::LowUnicode;
                } else {
                    self.start_unicode();
                }
            }
        }
        Ok(())
    }

    /// Append the UTF-8 encoding of a decoded `\uXXXX` value; a surrogate only stands in a pair.
    fn push_unicode(&mut self, value: u16) -> Result<(), JsonError> {
        let invalid = || {
            JsonError::InvalidData(format!(
                "invalid unicode escape '\\u{value:04x}', not part of a surrogate pair"
            ))
        };
        // strings are handed on as C strings, so a null character cannot be in one
        if value == 0 {
            return Err(JsonError::InvalidData(
                "invalid unicode escape '\\u0000': null character in a string".to_owned(),
            ));
        }
        let codepoint = if self.high_surrogate == 0 {
            match value {
                0xD800..=0xDBFF => {
                    // a high surrogate only stands at the start of a surrogate pair
                    self.high_surrogate = value;
                    self.escape = EscapeState::LowBackslash;
                    return Ok(());
                }
                0xDC00..=0xDFFF => return Err(invalid()),
                _ => u32::from(value),
            }
        } else {
            if !(0xDC00..=0xDFFF).contains(&value) {
                return Err(invalid());
            }
            let high = self.high_surrogate;
            self.high_surrogate = 0;
            0x10000 + ((u32::from(high) - 0xD800) << 10) + (u32::from(value) - 0xDC00)
        };
        let Some(c) = char::from_u32(codepoint) else {
            return Err(invalid());
        };
        let mut buf = [0u8; 4];
        self.acc
            .extend_from_slice(c.encode_utf8(&mut buf).as_bytes());
        Ok(())
    }

    /// Get the next token from the stream.
    fn next_token(&mut self, reader: &mut dyn Read) -> Result<Token, JsonError> {
        loop {
            // Need more data?
            if self.buf_offset >= self.buf_len {
                self.read_more_data(reader)?;
            }
            let data = self.buf[self.buf_offset];
            let (token, do_advance) = self.process_byte(data)?;
            if do_advance {
                self.buf_offset += 1;
            }
            if let Some(token) = token {
                return Ok(token);
            }
        }
    }

    // Return a cached version of the given string for reuse.
    fn cached_string(&mut self, newstr: &str) -> Arc<str> {
        if let Some(s) = self.string_cache.get(newstr) {
            Arc::clone(s)
        } else {
            let s: Arc<str> = Arc::from(newstr);
            self.string_cache.insert(Box::from(newstr), Arc::clone(&s));
            s
        }
    }
}

/// Unescape a character after a backslash.
fn unescape_char(data: u8) -> Option<u8> {
    match data {
        b'n' => Some(b'\n'),
        b't' => Some(b'\t'),
        b'r' => Some(b'\r'),
        b'b' => Some(b'\x08'),
        b'f' => Some(b'\x0c'),
        b'\\' => Some(b'\\'),
        b'"' => Some(b'"'),
        b'/' => Some(b'/'),
        _ => None,
    }
}

/// Convert a hex digit of a `\uXXXX` escape to its value.
fn hex_digit_value(data: u8) -> Option<u16> {
    match data {
        b'0'..=b'9' => Some(u16::from(data - b'0')),
        b'a'..=b'f' => Some(u16::from(data - b'a') + 10),
        b'A'..=b'F' => Some(u16::from(data - b'A') + 10),
        _ => None,
    }
}

/// The error for a byte that does not belong to the `\uXXXX` escape being read.
fn invalid_unicode_escape(data: u8) -> JsonError {
    JsonError::InvalidData(format!("invalid unicode escape char '{}'", data as char))
}

/// A streaming tokenizer JSON parser resistant to malicious input.
///
/// Use [`JsonParser::builder()`] to construct a parser with custom limits.
#[allow(clippy::struct_field_names)]
pub struct JsonParser {
    max_depth: NonZeroUsize,
    max_items: NonZeroUsize,
    max_quoted: NonZeroUsize,
}

impl JsonParser {
    /// Creates a builder for configuring parser limits.
    ///
    /// # Panics
    ///
    /// Cannot panic -- the default value (`u16::MAX`) is always non-zero.
    #[must_use]
    pub fn builder() -> JsonParserBuilder {
        let default = NonZeroUsize::new(usize::from(u16::MAX)).unwrap();
        JsonParserBuilder {
            max_depth: default,
            max_items: default,
            max_quoted: default,
        }
    }

    /// Creates a new parser with default (permissive) limits.
    ///
    /// # Panics
    ///
    /// Cannot panic -- the default value (`u16::MAX`) is always non-zero.
    #[must_use]
    pub fn new() -> Self {
        let default = NonZeroUsize::new(usize::from(u16::MAX)).unwrap();
        Self {
            max_depth: default,
            max_items: default,
            max_quoted: default,
        }
    }

    /// Parse JSON from a string.
    ///
    /// # Errors
    ///
    /// Returns [`JsonError::InvalidData`] if the JSON is malformed or exceeds
    /// the configured parser limits.
    pub fn load_from_str(&self, text: &str, flags: LoadFlags) -> Result<JsonNode, JsonError> {
        self.load(&mut text.as_bytes(), flags)
    }

    /// Parse JSON from a byte slice.
    ///
    /// # Errors
    ///
    /// Returns [`JsonError::InvalidData`] if the JSON is malformed or exceeds
    /// the configured parser limits.
    pub fn load_from_bytes(&self, data: &[u8], flags: LoadFlags) -> Result<JsonNode, JsonError> {
        self.load(&mut &data[..], flags)
    }

    /// Parse JSON from any reader.
    ///
    /// # Errors
    ///
    /// Returns [`JsonError::InvalidData`] if the JSON is malformed or exceeds
    /// the configured parser limits, or [`JsonError::IoError`] if the reader
    /// encounters an I/O error.
    pub fn load_from_reader(
        &self,
        reader: &mut dyn Read,
        flags: LoadFlags,
    ) -> Result<JsonNode, JsonError> {
        self.load(reader, flags)
    }

    fn check_depth(&self, depth: usize) -> Result<(), JsonError> {
        if depth > self.max_depth.get() {
            return Err(JsonError::InvalidData(format!(
                "structure too deep, limit was {}",
                self.max_depth.get(),
            )));
        }
        Ok(())
    }

    fn load(&self, reader: &mut dyn Read, flags: LoadFlags) -> Result<JsonNode, JsonError> {
        let mut helper = Helper::new(self.max_quoted.get(), flags);

        let token = helper.next_token(reader)?;
        match token {
            Token::ObjectStart => {
                let obj = self.load_object(&mut helper, reader)?;
                Ok(JsonNode::Object(Arc::new(Mutex::new(obj))))
            }
            Token::ArrayStart => {
                let arr = self.load_array(&mut helper, reader)?;
                Ok(JsonNode::Array(Arc::new(Mutex::new(arr))))
            }
            Token::String(s) => Ok(JsonNode::Str(Arc::from(s.as_str()))),
            Token::Raw(s) => Ok(JsonNode::Raw(Arc::from(s.as_str()))),
            _ => Err(JsonError::InvalidData(
                "invalid JSON; token was not object, array, string or raw".to_owned(),
            )),
        }
    }

    fn load_array(
        &self,
        helper: &mut Helper,
        reader: &mut dyn Read,
    ) -> Result<JsonArray, JsonError> {
        let mut arr = JsonArray::new();

        helper.depth += 1;
        self.check_depth(helper.depth)?;

        loop {
            let token = helper.next_token(reader)?;
            match token {
                Token::ArrayEnd => break,
                Token::ObjectStart => {
                    let obj = self.load_object(helper, reader)?;
                    arr.add_object(Arc::new(Mutex::new(obj)));
                }
                Token::ArrayStart => {
                    let inner = self.load_array(helper, reader)?;
                    arr.add_array(Arc::new(Mutex::new(inner)));
                }
                Token::String(s) => {
                    arr.add_node(Arc::new(JsonNode::Str(Arc::from(s.as_str()))));
                }
                Token::Raw(s) => {
                    arr.add_node(Arc::new(JsonNode::Raw(Arc::from(s.as_str()))));
                }
                Token::Null => {
                    return Err(JsonError::InvalidData(
                        "null values not expected in array".to_owned(),
                    ));
                }
                _ => {
                    return Err(JsonError::InvalidData(
                        "object delimiter not expected in array".to_owned(),
                    ));
                }
            }
            if arr.len() > self.max_items.get() {
                return Err(JsonError::InvalidData(format!(
                    "too many items in array, limit was {}",
                    self.max_items
                )));
            }
        }
        helper.depth -= 1;
        Ok(arr)
    }

    fn load_object(
        &self,
        helper: &mut Helper,
        reader: &mut dyn Read,
    ) -> Result<JsonObject, JsonError> {
        let mut obj = JsonObject::new();

        helper.depth += 1;
        self.check_depth(helper.depth)?;

        loop {
            // "key" : value
            let token1 = helper.next_token(reader)?;
            let key = match token1 {
                Token::ObjectEnd => break,
                Token::String(s) => helper.cached_string(&s),
                _ => {
                    let context = helper.buffer_context();
                    return Err(JsonError::InvalidData(format!(
                        "expected quoted key, got '{context}' on line {}",
                        helper.line_count
                    )));
                }
            };

            let token2 = helper.next_token(reader)?;
            if token2 != Token::ObjectDelim {
                return Err(JsonError::InvalidData(format!(
                    "did not find object delimiter ':' on line {}",
                    helper.line_count
                )));
            }

            let token3 = helper.next_token(reader)?;
            let node = match token3 {
                Token::ObjectStart => {
                    let inner = self.load_object(helper, reader)?;
                    Arc::new(JsonNode::Object(Arc::new(Mutex::new(inner))))
                }
                Token::ArrayStart => {
                    let inner = self.load_array(helper, reader)?;
                    Arc::new(JsonNode::Array(Arc::new(Mutex::new(inner))))
                }
                Token::String(s) => Arc::new(JsonNode::Str(Arc::from(s.as_str()))),
                Token::Null => Arc::new(JsonNode::Null),
                Token::Raw(s) => Arc::new(JsonNode::Raw(Arc::from(s.as_str()))),
                _ => {
                    return Err(JsonError::InvalidData(format!(
                        "unexpected token for object value on line {}",
                        helper.line_count
                    )));
                }
            };

            obj.add_node_internal(key, node, helper.flags);

            if obj.len() > self.max_items.get() {
                return Err(JsonError::InvalidData(format!(
                    "too many items in object, limit was {}",
                    self.max_items
                )));
            }
        }
        helper.depth -= 1;
        Ok(obj)
    }
}

impl Default for JsonParser {
    fn default() -> Self {
        Self::new()
    }
}

/// Builder for [`JsonParser`].
#[allow(clippy::struct_field_names)]
pub struct JsonParserBuilder {
    max_depth: NonZeroUsize,
    max_items: NonZeroUsize,
    max_quoted: NonZeroUsize,
}

impl JsonParserBuilder {
    /// Sets the maximum nesting depth.
    pub fn max_depth(mut self, max_depth: NonZeroUsize) -> Self {
        self.max_depth = max_depth;
        self
    }

    /// Sets the maximum number of items in an array or object.
    pub fn max_items(mut self, max_items: NonZeroUsize) -> Self {
        self.max_items = max_items;
        self
    }

    /// Sets the maximum length of a quoted string.
    pub fn max_quoted(mut self, max_quoted: NonZeroUsize) -> Self {
        self.max_quoted = max_quoted;
        self
    }

    /// Builds the parser.
    pub fn build(self) -> JsonParser {
        JsonParser {
            max_depth: self.max_depth,
            max_items: self.max_items,
            max_quoted: self.max_quoted,
        }
    }
}

#[cfg(test)]
mod parser_tests {
    use super::*;
    use crate::Bitflags;

    #[test]
    fn unescape_char_valid() {
        assert_eq!(unescape_char(b'n'), Some(b'\n'));
        assert_eq!(unescape_char(b't'), Some(b'\t'));
        assert_eq!(unescape_char(b'r'), Some(b'\r'));
        assert_eq!(unescape_char(b'b'), Some(b'\x08'));
        assert_eq!(unescape_char(b'f'), Some(b'\x0c'));
        assert_eq!(unescape_char(b'\\'), Some(b'\\'));
        assert_eq!(unescape_char(b'"'), Some(b'"'));
        assert_eq!(unescape_char(b'/'), Some(b'/'));
    }

    #[test]
    fn unescape_char_invalid() {
        assert_eq!(unescape_char(b'p'), None);
        assert_eq!(unescape_char(b'a'), None);
        assert_eq!(unescape_char(b'0'), None);
        assert_eq!(unescape_char(b'v'), None);
        assert_eq!(unescape_char(b'x'), None);
    }

    #[test]
    fn hex_digit_values() {
        assert_eq!(hex_digit_value(b'0'), Some(0));
        assert_eq!(hex_digit_value(b'9'), Some(9));
        assert_eq!(hex_digit_value(b'a'), Some(10));
        assert_eq!(hex_digit_value(b'F'), Some(15));
        assert_eq!(hex_digit_value(b'g'), None);
        assert_eq!(hex_digit_value(b' '), None);
    }

    fn parser_with_limits(depth: usize, items: usize, quoted: usize) -> JsonParser {
        JsonParser::builder()
            .max_depth(NonZeroUsize::new(depth).unwrap())
            .max_items(NonZeroUsize::new(items).unwrap())
            .max_quoted(NonZeroUsize::new(quoted).unwrap())
            .build()
    }

    fn assert_err_contains(input: &str, parser: &JsonParser, expected_substr: &str) {
        let result = parser.load_from_str(input, LoadFlags::empty());
        match result {
            Err(JsonError::InvalidData(msg)) => {
                assert!(
                    msg.contains(expected_substr),
                    "error message '{msg}' did not contain '{expected_substr}'"
                );
            }
            Err(other) => panic!("expected InvalidData, got {other:?}"),
            Ok(_) => panic!("expected error for input: {input:?}"),
        }
    }

    // -- Error: incomplete data from stream --
    #[test]
    fn err_incomplete_data() {
        let parser = parser_with_limits(10, 10, 100);
        for input in ["", "\"hello", "{\"key\": 1", "[1, 2"] {
            assert_err_contains(input, &parser, "incomplete data from stream");
        }
    }

    // -- Error: invalid escape char --
    #[test]
    fn err_invalid_escape_char() {
        let parser = parser_with_limits(10, 10, 100);
        for input in [
            "\"\\p\"",              // in a bare string
            "{\"ke\\y\": 1}",       // in an object key
            "{\"key\": \"va\\l\"}", // in an object value
        ] {
            assert_err_contains(input, &parser, "invalid escape char");
        }
    }

    // -- Error: token too long --
    #[test]
    fn err_token_too_long() {
        let parser = parser_with_limits(10, 100, 3);
        // "abc" (3 chars) should pass, "abcd" and "hello" (>3 chars) should fail
        let result = parser.load_from_str("\"abc\"", LoadFlags::empty());
        assert!(result.is_ok(), "3-char string should be within limit of 3");
        for input in ["\"abcd\"", "\"hello\""] {
            assert_err_contains(input, &parser, "token too long");
        }
    }

    // -- Error: too many newlines --
    #[test]
    fn err_too_many_newlines() {
        let parser = parser_with_limits(10, 10, 10);
        // NEWLINE_MAX is 5; need more than 5+1=6 consecutive newlines to trigger
        assert_err_contains("\n\n\n\n\n\n\n[]", &parser, "too many newlines");
    }

    #[test]
    fn err_newlines_at_limit_passes() {
        let parser = parser_with_limits(10, 10, 10);
        // 6 newlines should still pass (count > 5 triggers on 7th)
        let result = parser.load_from_str("\n\n\n\n\n\n[]", LoadFlags::empty());
        assert!(result.is_ok(), "6 newlines should be within limit");
    }

    // -- Error: too much whitespace --
    #[test]
    fn err_too_much_whitespace() {
        let parser = parser_with_limits(10, 10, 10);
        // At depth 0, whitespace_max = INDENT_MAX * (0+1) = 8
        for input in [
            "         []",          // 9 spaces
            "\t\t\t\t\t\t\t\t\t[]", // 9 tabs
        ] {
            assert_err_contains(input, &parser, "too much whitespace");
        }
    }

    // -- Error: ASCII control character --
    #[test]
    fn err_control_char() {
        let parser = parser_with_limits(10, 10, 100);
        for input in ["\x01", "\x02", "\x7f"] {
            assert_err_contains(input, &parser, "ASCII control character detected");
        }
    }

    // -- Error: structure too deep --
    #[test]
    fn err_depth_nested_objects() {
        let parser = parser_with_limits(3, 10, 10);
        assert_err_contains(
            "{\"one\": {\"two\": {\"three\": []}}}",
            &parser,
            "structure too deep",
        );
    }

    #[test]
    fn err_depth_nested_arrays() {
        let parser = parser_with_limits(2, 10, 10);
        assert_err_contains("[[[1]]]", &parser, "structure too deep");
    }

    #[test]
    fn err_depth_at_limit_passes() {
        let parser = parser_with_limits(2, 10, 10);
        // 2 levels of nesting should pass
        let result = parser.load_from_str("[[1]]", LoadFlags::empty());
        assert!(result.is_ok(), "2 levels should be within depth limit of 2");
    }

    // -- Error: invalid top-level token --
    #[test]
    fn err_top_level_invalid_token() {
        let parser = parser_with_limits(10, 10, 10);
        for input in [":1", "}", "]"] {
            assert_err_contains(
                input,
                &parser,
                "invalid JSON; token was not object, array, string or raw",
            );
        }
        // Top-level null without any terminator causes the tokenizer to run
        // out of data before emitting a token (since null is accumulated as
        // raw bytes until a delimiter is encountered).
        assert_err_contains("null", &parser, "incomplete data from stream");
        // Null is valid as an object value, not as a top-level token. Wrapping
        // in an array confirms that null hits the 'not expected in array' path
        // since arrays don't accept Null tokens.
        let parser2 = parser_with_limits(10, 10, 100);
        let result = parser2.load_from_str("[null]", LoadFlags::empty());
        assert!(result.is_err());
    }

    // -- Error: object delimiter in array --
    #[test]
    fn err_delimiter_in_array() {
        let parser = parser_with_limits(10, 10, 100);
        for input in ["[\"one\": true]", "[\n\"one\":]"] {
            assert_err_contains(input, &parser, "object delimiter not expected in array");
        }
    }

    // -- Error: too many items in array --
    #[test]
    fn err_too_many_items_array() {
        let parser = parser_with_limits(10, 3, 10);
        assert_err_contains("[1,2,3,4]", &parser, "too many items in array");
    }

    #[test]
    fn err_too_many_items_array_at_limit_passes() {
        let parser = parser_with_limits(10, 3, 10);
        let result = parser.load_from_str("[1,2,3]", LoadFlags::empty());
        assert!(result.is_ok(), "3 items should be within limit of 3");
    }

    // -- Error: expected quoted key (unquoted key) --
    #[test]
    fn err_unquoted_key() {
        let parser = parser_with_limits(10, 10, 100);
        assert_err_contains("{one: true}", &parser, "expected quoted key");
    }

    #[test]
    fn err_comma_as_object_key_delimiter() {
        let parser = parser_with_limits(10, 10, 100);
        // {"one", true} -- comma after key instead of colon
        assert_err_contains(
            "{\"one\", true}",
            &parser,
            "did not find object delimiter ':'",
        );
    }

    // -- Error: missing object delimiter ':' --
    #[test]
    fn err_missing_object_delimiter() {
        let parser = parser_with_limits(10, 10, 100);
        // {"key" "value"} -- missing : between key and value
        assert_err_contains(
            "{\"key\" \"value\"}",
            &parser,
            "did not find object delimiter",
        );
    }

    // -- Error: unexpected token for object value --
    #[test]
    fn err_unexpected_object_value_close_bracket() {
        let parser = parser_with_limits(10, 10, 100);
        // {"key": ] -- ] is not a valid value
        assert_err_contains("{\"key\": ]", &parser, "unexpected token for object value");
    }

    #[test]
    fn err_unexpected_object_value_colon() {
        let parser = parser_with_limits(10, 10, 100);
        // {"key": : -- : is not a valid value
        assert_err_contains("{\"key\": :}", &parser, "unexpected token for object value");
    }

    // -- Error: too many items in object --
    #[test]
    fn err_too_many_items_object() {
        let parser = parser_with_limits(10, 2, 10);
        assert_err_contains(
            "{\"a\": 1, \"b\": 2, \"c\": 3}",
            &parser,
            "too many items in object",
        );
    }

    #[test]
    fn err_too_many_items_object_at_limit_passes() {
        let parser = parser_with_limits(10, 2, 10);
        let result = parser.load_from_str("{\"a\": 1, \"b\": 2}", LoadFlags::empty());
        assert!(result.is_ok(), "2 items should be within limit of 2");
    }
}
