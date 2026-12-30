// Copyright (c) 2026 Aegisub contributors
//
// Permission to use, copy, modify, and distribute this software for any
// purpose with or without fee is hereby granted, provided that the above
// copyright notice and this permission notice appear in all copies.

#include "libaegisub/utf_offset_map.h"

#include <unicode/uchar.h>

namespace agi {
namespace {

inline bool is_continuation(unsigned char c) {
	return (c & 0xC0) == 0x80;
}

inline unsigned char ascii_lower(unsigned char c) {
	return (c >= 'A' && c <= 'Z') ? static_cast<unsigned char>(c - 'A' + 'a') : c;
}

inline bool iequals_ascii(std::string_view a, std::string_view b) {
	if (a.size() != b.size()) return false;
	for (size_t i = 0; i < a.size(); ++i) {
		if (ascii_lower(static_cast<unsigned char>(a[i])) != ascii_lower(static_cast<unsigned char>(b[i])))
			return false;
	}
	return true;
}

struct DecodedChar {
	char32_t codepoint;
	size_t utf8_len;
	size_t utf16_len;
};

DecodedChar decode_utf8_at(std::string_view text, size_t pos) {
	const size_t n = text.size();
	const auto b0 = static_cast<unsigned char>(text[pos]);

	if (b0 < 0x80)
		return {b0, 1, 1};

	if (b0 >= 0xC2 && b0 <= 0xDF && pos + 1 < n) {
		const auto b1 = static_cast<unsigned char>(text[pos + 1]);
		if (is_continuation(b1)) {
			const char32_t cp = (static_cast<char32_t>(b0 & 0x1F) << 6) | (b1 & 0x3F);
			return {cp, 2, 1};
		}
	}
	else if (b0 >= 0xE0 && b0 <= 0xEF && pos + 2 < n) {
		const auto b1 = static_cast<unsigned char>(text[pos + 1]);
		const auto b2 = static_cast<unsigned char>(text[pos + 2]);
		if (is_continuation(b1) && is_continuation(b2) &&
			!(b0 == 0xE0 && b1 < 0xA0) &&
			!(b0 == 0xED && b1 >= 0xA0))
		{
			const char32_t cp = (static_cast<char32_t>(b0 & 0x0F) << 12) |
				(static_cast<char32_t>(b1 & 0x3F) << 6) |
				(b2 & 0x3F);
			return {cp, 3, 1};
		}
	}
	else if (b0 >= 0xF0 && b0 <= 0xF4 && pos + 3 < n) {
		const auto b1 = static_cast<unsigned char>(text[pos + 1]);
		const auto b2 = static_cast<unsigned char>(text[pos + 2]);
		const auto b3 = static_cast<unsigned char>(text[pos + 3]);
		if (is_continuation(b1) && is_continuation(b2) && is_continuation(b3) &&
			!(b0 == 0xF0 && b1 < 0x90) &&
			!(b0 == 0xF4 && b1 >= 0x90))
		{
			const char32_t cp = (static_cast<char32_t>(b0 & 0x07) << 18) |
				(static_cast<char32_t>(b1 & 0x3F) << 12) |
				(static_cast<char32_t>(b2 & 0x3F) << 6) |
				(b3 & 0x3F);
			return {cp, 4, 2};
		}
	}

	return {0xFFFD, 1, 1};
}

} // namespace

TextDirection TextDirectionFromString(std::string_view value) {
	if (iequals_ascii(value, "ltr")) return TextDirection::LTR;
	if (iequals_ascii(value, "rtl")) return TextDirection::RTL;
	return TextDirection::Auto;
}

const char *TextDirectionToString(TextDirection dir) {
	switch (dir) {
		case TextDirection::LTR: return "ltr";
		case TextDirection::RTL: return "rtl";
		case TextDirection::Auto:
		default: return "auto";
	}
}

bool DetectAssTextIsRtl(std::string_view utf8_text) {
	if (utf8_text.empty()) return false;

	const size_t last_close = utf8_text.rfind('}');
	size_t i = 0;
	const size_t n = utf8_text.size();

	while (i < n) {
		if (utf8_text[i] == '{' && last_close != std::string_view::npos && i < last_close) {
			const size_t close = utf8_text.find('}', i + 1);
			if (close != std::string_view::npos && close <= last_close) {
				i = close + 1;
				continue;
			}
		}

		if (utf8_text[i] == '\\' && i + 1 < n) {
			const char next = utf8_text[i + 1];
			if (next == 'N' || next == 'n' || next == 'h') {
				i += 2;
				continue;
			}
		}

		const DecodedChar ch = decode_utf8_at(utf8_text, i);
		const UCharDirection dir = u_charDirection(static_cast<UChar32>(ch.codepoint));
		if (dir == U_RIGHT_TO_LEFT || dir == U_RIGHT_TO_LEFT_ARABIC)
			return true;
		if (dir == U_LEFT_TO_RIGHT)
			return false;

		i += ch.utf8_len;
	}

	return false;
}

UtfOffsetMap::UtfOffsetMap(std::string_view utf8_text) {
	SetText(utf8_text);
}

void UtfOffsetMap::SetText(std::string_view utf8_text) {
	if (!utf8_to_utf16_.empty() && utf8_text == text_)
		return;

	text_.assign(utf8_text.data(), utf8_text.size());

	const size_t utf8_len = text_.size();
	utf8_to_utf16_.assign(utf8_len + 1, 0);
	utf16_to_utf8_.clear();
	utf16_to_utf8_.reserve(utf8_len + 1);

	size_t i = 0;
	size_t u16 = 0;
	while (i < utf8_len) {
		const DecodedChar ch = decode_utf8_at(text_, i);
		for (size_t b = 0; b < ch.utf8_len; ++b)
			utf8_to_utf16_[i + b] = u16;
		for (size_t w = 0; w < ch.utf16_len; ++w)
			utf16_to_utf8_.push_back(i);

		i += ch.utf8_len;
		u16 += ch.utf16_len;
	}

	utf8_to_utf16_[utf8_len] = u16;
	utf16_to_utf8_.push_back(utf8_len);
}

size_t UtfOffsetMap::Utf8ToUtf16(size_t utf8_offset) const {
	if (utf8_to_utf16_.empty()) return 0;
	if (utf8_offset >= utf8_to_utf16_.size()) return utf8_to_utf16_.back();
	return utf8_to_utf16_[utf8_offset];
}

size_t UtfOffsetMap::Utf16ToUtf8(size_t utf16_offset) const {
	if (utf16_to_utf8_.empty()) return 0;
	if (utf16_offset >= utf16_to_utf8_.size()) return utf16_to_utf8_.back();
	return utf16_to_utf8_[utf16_offset];
}

std::pair<size_t, size_t> UtfOffsetMap::Utf8RangeToUtf16(size_t start, size_t end) const {
	return {Utf8ToUtf16(start), Utf8ToUtf16(end)};
}

std::pair<size_t, size_t> UtfOffsetMap::Utf16RangeToUtf8(size_t start, size_t end) const {
	return {Utf16ToUtf8(start), Utf16ToUtf8(end)};
}

} // namespace agi
