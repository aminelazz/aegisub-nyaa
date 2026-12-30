// Copyright (c) 2026 Aegisub contributors
//
// Permission to use, copy, modify, and distribute this software for any
// purpose with or without fee is hereby granted, provided that the above
// copyright notice and this permission notice appear in all copies.

#include <main.h>
#include <util.h>

#include <libaegisub/utf_offset_map.h>

#include <string_view>

TEST(lagi_utf_offset_map, empty_and_clamping) {
	agi::UtfOffsetMap map;
	EXPECT_EQ(0u, map.Utf8Length());
	EXPECT_EQ(0u, map.Utf16Length());
	EXPECT_EQ(0u, map.Utf8ToUtf16(0));
	EXPECT_EQ(0u, map.Utf8ToUtf16(99));
	EXPECT_EQ(0u, map.Utf16ToUtf8(0));
	EXPECT_EQ(0u, map.Utf16ToUtf8(99));

	map.SetText("");
	EXPECT_EQ(0u, map.Utf8Length());
	EXPECT_EQ(0u, map.Utf16Length());
	EXPECT_EQ(0u, map.Utf8ToUtf16(5));
	EXPECT_EQ(0u, map.Utf16ToUtf8(5));

	map.SetText("abc");
	EXPECT_EQ(3u, map.Utf8Length());
	EXPECT_EQ(3u, map.Utf16Length());
	EXPECT_EQ(3u, map.Utf8ToUtf16(100));
	EXPECT_EQ(3u, map.Utf16ToUtf8(100));

	// Re-setting same text keeps cache valid.
	map.SetText("abc");
	EXPECT_EQ(2u, map.Utf8ToUtf16(2));
	EXPECT_EQ(2u, map.Utf16ToUtf8(2));

	// Overwriting with shorter text updates bounds cleanly.
	map.SetText("x");
	EXPECT_EQ(1u, map.Utf8Length());
	EXPECT_EQ(1u, map.Utf16Length());
	EXPECT_EQ(1u, map.Utf8ToUtf16(3));
	EXPECT_EQ(1u, map.Utf16ToUtf8(3));
}

TEST(lagi_utf_offset_map, ascii_and_ass_tags) {
	constexpr std::string_view text = R"({\pos(100,200)\i1}Hello\NWorld)";
	agi::UtfOffsetMap map(text);

	EXPECT_EQ(text.size(), map.Utf8Length());
	EXPECT_EQ(text.size(), map.Utf16Length());

	for (size_t i = 0; i <= text.size(); ++i) {
		EXPECT_EQ(i, map.Utf8ToUtf16(i));
		EXPECT_EQ(i, map.Utf16ToUtf8(i));
	}

	auto slice_u16 = [&](size_t u16_start, size_t u16_end) {
		auto [u8_start, u8_end] = map.Utf16RangeToUtf8(u16_start, u16_end);
		return text.substr(u8_start, u8_end - u8_start);
	};

	EXPECT_EQ(R"({\pos(100,200)\i1})", slice_u16(0, 18));
	EXPECT_EQ("Hello", slice_u16(18, 23));
	EXPECT_EQ(R"(\N)", slice_u16(23, 25));
	EXPECT_EQ("World", slice_u16(25, 30));
}

TEST(lagi_utf_offset_map, arabic_hebrew_mixed_with_ass_tags) {
	// Arabic with ASS tag and trailing Arabic question mark:
	// "{\i1}" (5 B / 5 U16) + "مرحبا" (10 B / 5 U16) + " " (1 B / 1 U16) +
	// "بالعالم" (14 B / 7 U16) + "!" (1 B / 1 U16) + "؟" (2 B / 1 U16)
	constexpr std::string_view ar = "{\\i1}مرحبا بالعالم!؟";
	agi::UtfOffsetMap ar_map(ar);

	EXPECT_EQ(33u, ar_map.Utf8Length());
	EXPECT_EQ(20u, ar_map.Utf16Length());
	EXPECT_GT(ar_map.Utf8Length(), ar_map.Utf16Length());

	EXPECT_EQ(5u, ar_map.Utf8ToUtf16(5));
	EXPECT_EQ(5u, ar_map.Utf16ToUtf8(5));
	EXPECT_EQ(10u, ar_map.Utf8ToUtf16(15));
	EXPECT_EQ(15u, ar_map.Utf16ToUtf8(10));
	EXPECT_EQ(11u, ar_map.Utf8ToUtf16(16));
	EXPECT_EQ(16u, ar_map.Utf16ToUtf8(11));
	EXPECT_EQ(18u, ar_map.Utf8ToUtf16(30));
	EXPECT_EQ(30u, ar_map.Utf16ToUtf8(18));
	EXPECT_EQ(19u, ar_map.Utf8ToUtf16(31));
	EXPECT_EQ(31u, ar_map.Utf16ToUtf8(19));
	EXPECT_EQ(20u, ar_map.Utf8ToUtf16(33));
	EXPECT_EQ(33u, ar_map.Utf16ToUtf8(20));

	// Mid-codepoint UTF-8 byte snaps to the start of its UTF-16 character.
	EXPECT_EQ(5u, ar_map.Utf8ToUtf16(6));
	EXPECT_EQ(19u, ar_map.Utf8ToUtf16(32));

	auto ar_slice = [&](size_t u16_start, size_t u16_end) {
		auto [u8_start, u8_end] = ar_map.Utf16RangeToUtf8(u16_start, u16_end);
		return ar.substr(u8_start, u8_end - u8_start);
	};
	EXPECT_EQ("{\\i1}", ar_slice(0, 5));
	EXPECT_EQ("مرحبا", ar_slice(5, 10));
	EXPECT_EQ("بالعالم", ar_slice(11, 18));
	EXPECT_EQ("!؟", ar_slice(18, 20));

	// Hebrew with ASS tag:
	// "{\b1}" (5 B / 5 U16) + "שלום" (8 B / 4 U16) + " " (1 B / 1 U16) +
	// "עולם" (8 B / 4 U16) + "!" (1 B / 1 U16)
	constexpr std::string_view he = "{\\b1}שלום עולם!";
	agi::UtfOffsetMap he_map(he);

	EXPECT_EQ(23u, he_map.Utf8Length());
	EXPECT_EQ(15u, he_map.Utf16Length());

	auto he_slice = [&](size_t u16_start, size_t u16_end) {
		auto [u8_start, u8_end] = he_map.Utf16RangeToUtf8(u16_start, u16_end);
		return he.substr(u8_start, u8_end - u8_start);
	};
	EXPECT_EQ("{\\b1}", he_slice(0, 5));
	EXPECT_EQ("שלום", he_slice(5, 9));
	EXPECT_EQ("עולם", he_slice(10, 14));
	EXPECT_EQ("!", he_slice(14, 15));
}

TEST(lagi_utf_offset_map, surrogate_pairs_emojis) {
	// Pure emojis: 2 codepoints -> 8 UTF-8 bytes, 4 UTF-16 code units.
	constexpr std::string_view emojis = "🎬🔥";
	agi::UtfOffsetMap emoji_map(emojis);

	EXPECT_EQ(8u, emoji_map.Utf8Length());
	EXPECT_EQ(4u, emoji_map.Utf16Length());
	EXPECT_EQ(0u, emoji_map.Utf8ToUtf16(0));
	EXPECT_EQ(2u, emoji_map.Utf8ToUtf16(4));
	EXPECT_EQ(4u, emoji_map.Utf8ToUtf16(8));
	EXPECT_EQ(0u, emoji_map.Utf16ToUtf8(0));
	EXPECT_EQ(4u, emoji_map.Utf16ToUtf8(2));
	EXPECT_EQ(8u, emoji_map.Utf16ToUtf8(4));

	// Low surrogate indices snap cleanly to the start of the emoji.
	EXPECT_EQ(0u, emoji_map.Utf16ToUtf8(1));
	EXPECT_EQ(4u, emoji_map.Utf16ToUtf8(3));

	// Mid-codepoint UTF-8 indices snap cleanly to the start of the emoji.
	EXPECT_EQ(0u, emoji_map.Utf8ToUtf16(1));
	EXPECT_EQ(0u, emoji_map.Utf8ToUtf16(2));
	EXPECT_EQ(0u, emoji_map.Utf8ToUtf16(3));
	EXPECT_EQ(2u, emoji_map.Utf8ToUtf16(5));
	EXPECT_EQ(2u, emoji_map.Utf8ToUtf16(6));
	EXPECT_EQ(2u, emoji_map.Utf8ToUtf16(7));

	// Mixed ASS tag + emoji + Arabic + emoji + punctuation:
	// "{\i1}" (5 B / 5 U16) + "🎬" (4 B / 2 U16) + " " (1 B / 1 U16) +
	// "مرحبا" (10 B / 5 U16) + " " (1 B / 1 U16) + "🔥" (4 B / 2 U16) + "!" (1 B / 1 U16)
	constexpr std::string_view mixed = "{\\i1}🎬 مرحبا 🔥!";
	agi::UtfOffsetMap mixed_map(mixed);

	EXPECT_EQ(26u, mixed_map.Utf8Length());
	EXPECT_EQ(17u, mixed_map.Utf16Length());

	auto slice_u16 = [&](size_t u16_start, size_t u16_end) {
		auto [u8_start, u8_end] = mixed_map.Utf16RangeToUtf8(u16_start, u16_end);
		return mixed.substr(u8_start, u8_end - u8_start);
	};
	EXPECT_EQ("{\\i1}", slice_u16(0, 5));
	EXPECT_EQ("🎬", slice_u16(5, 7));
	EXPECT_EQ("مرحبا", slice_u16(8, 13));
	EXPECT_EQ("🔥", slice_u16(14, 16));
	EXPECT_EQ("!", slice_u16(16, 17));

	// Round-trip every valid UTF-8 boundary.
	const size_t boundaries[] = {0, 5, 9, 10, 20, 21, 25, 26};
	for (size_t b : boundaries) {
		EXPECT_EQ(b, mixed_map.Utf16ToUtf8(mixed_map.Utf8ToUtf16(b)));
	}
	// Low surrogate offsets inside mixed string snap to emoji starts.
	EXPECT_EQ(5u, mixed_map.Utf16ToUtf8(6));
	EXPECT_EQ(21u, mixed_map.Utf16ToUtf8(15));
}

TEST(lagi_utf_offset_map, reversed_selection_ranges) {
	constexpr std::string_view text = "{\\i1}مرحبا 🔥!";
	agi::UtfOffsetMap map(text);

	// "مرحبا" spans UTF-8 [5, 15], UTF-16 [5, 10].
	auto u16_rev = map.Utf8RangeToUtf16(15, 5);
	EXPECT_EQ(10u, u16_rev.first);
	EXPECT_EQ(5u, u16_rev.second);

	auto u8_rev = map.Utf16RangeToUtf8(10, 5);
	EXPECT_EQ(15u, u8_rev.first);
	EXPECT_EQ(5u, u8_rev.second);
}

TEST(lagi_utf_offset_map, detect_ass_text_is_rtl) {
	EXPECT_TRUE(agi::DetectAssTextIsRtl("{\\i1}مرحبا بالعالم!؟"));
	EXPECT_TRUE(agi::DetectAssTextIsRtl("{\\pos(100,200)}שלום"));
	EXPECT_TRUE(agi::DetectAssTextIsRtl("مرحبا"));
	EXPECT_TRUE(agi::DetectAssTextIsRtl("{\\i1}\\Nمرحبا"));
	EXPECT_TRUE(agi::DetectAssTextIsRtl("🎬 مرحبا"));
	EXPECT_TRUE(agi::DetectAssTextIsRtl("{مرحبا")); // Unclosed brace is plain text

	EXPECT_FALSE(agi::DetectAssTextIsRtl(R"({\pos(100,200)\i1}Hello\NWorld)"));
	EXPECT_FALSE(agi::DetectAssTextIsRtl("{\\i1}12345"));
	EXPECT_FALSE(agi::DetectAssTextIsRtl(""));
	EXPECT_FALSE(agi::DetectAssTextIsRtl("{\\i1}"));

	EXPECT_EQ(agi::TextDirection::Auto, agi::TextDirectionFromString("auto"));
	EXPECT_EQ(agi::TextDirection::Auto, agi::TextDirectionFromString("unknown"));
	EXPECT_EQ(agi::TextDirection::LTR, agi::TextDirectionFromString("LTR"));
	EXPECT_EQ(agi::TextDirection::RTL, agi::TextDirectionFromString("rtl"));
	EXPECT_STREQ("auto", agi::TextDirectionToString(agi::TextDirection::Auto));
	EXPECT_STREQ("ltr", agi::TextDirectionToString(agi::TextDirection::LTR));
	EXPECT_STREQ("rtl", agi::TextDirectionToString(agi::TextDirection::RTL));
}
