// AS3 bytecode (larp/formats/abc.h): the tests of larp-formats abc.rs
// (upstream larp #3135 and #5365).
#include <algorithm>
#include <cstdio>
#include <format>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "check.h"
#include "larp/formats/abc.h"

using namespace larp;

namespace {

using Bytes = std::vector<u8>;

std::span<const u8> bytes_of(std::string_view text) {
  return std::span<const u8>(reinterpret_cast<const u8*>(text.data()), text.size());
}

/// The QNames (package, name) of a body this writer made, decoded apart
/// from the rewriter, and the rest of the ABC after the multiname pool.
std::pair<std::vector<std::pair<std::string, std::string>>, std::span<const u8>> qnames(std::span<const u8> body) {
  const auto u = [&body](usize& at) {
    usize value = 0;
    for (usize shift = 0; shift < 35; shift += 7) {
      const u8 b = body[at++];
      value |= static_cast<usize>(b & 127) << shift;
      if ((b & 128) == 0) return value;
    }
    // A bad integer.
    bool read = false;
    CHECK(read);
    return value;
  };
  const std::span<const u8> after_flags = body.subspan(4);
  usize at = 4 + static_cast<usize>(std::ranges::find(after_flags, u8{0}) - after_flags.begin()) + 1 + 4;
  CHECK(body[at] == 0 && body[at + 1] == 0 && body[at + 2] == 0);
  at += 3;
  usize count = u(at);
  std::vector<std::string> strings = {""};
  for (usize i = 1; i < count; ++i) {
    const usize len = u(at);
    strings.emplace_back(reinterpret_cast<const char*>(body.data() + at), len);
    at += len;
  }
  count = u(at);
  std::vector<usize> namespaces = {0};
  for (usize i = 1; i < count; ++i) {
    CHECK(body[at] == 0x16);
    ++at;
    namespaces.push_back(u(at));
  }
  CHECK(u(at) == 0);
  count = u(at);
  std::vector<std::pair<std::string, std::string>> names;
  for (usize i = 1; i < count; ++i) {
    CHECK(body[at] == 7);
    ++at;
    const usize ns = u(at);
    const usize name = u(at);
    names.emplace_back(strings[namespaces[ns]], strings[name]);
  }
  return {names, body.subspan(at)};
}

/// Where `code` first occurs in `body`; nullopt when it does not.
std::optional<usize> at(const Bytes& body, std::initializer_list<u8> code) {
  const auto found = std::ranges::search(body, code);
  if (found.empty()) return std::nullopt;
  return static_cast<usize>(found.begin() - body.begin());
}

}  // namespace

TEST(abc_u30_takes_seven_bits_a_byte_low_first) {
  Bytes out;
  for (const u32 value : {0u, 0x7Fu, 0x80u, 0x3FFFu, 0x4000u}) abc::put_u30(out, value);
  CHECK((out == Bytes{0x00, 0x7F, 0x80, 0x01, 0xFF, 0x7F, 0x80, 0x80, 0x01}));
}

TEST(abc_u30_reader_rejects_bits_above_the_30_bit_limit) {
  usize at = 0;
  const Bytes widest = {0xFF, 0xFF, 0xFF, 0xFF, 0x03};
  CHECK(abc::read_u30(widest, at) == std::optional<u32>(0x3FFF'FFFF));
  CHECK(at == widest.size());
  at = 0;
  const Bytes too_wide = {0xFF, 0xFF, 0xFF, 0xFF, 0x04};
  CHECK(!abc::read_u30(too_wide, at).has_value());
}

TEST(abc_u32_reader_takes_the_full_32_bits_but_no_more) {
  usize at = 0;
  CHECK(abc::read_u32(Bytes{0xFF, 0xFF, 0xFF, 0xFF, 0x0F}, at) == std::optional<u32>(0xFFFF'FFFF));
  CHECK(at == 5);
  at = 0;
  CHECK(abc::read_u32(Bytes{0x80, 0x80, 0x80, 0x80, 0x04}, at) == std::optional<u32>(0x4000'0000));
  at = 0;
  CHECK(!abc::read_u32(Bytes{0xFF, 0xFF, 0xFF, 0xFF, 0x10}, at).has_value());
  at = 0;
  CHECK(!abc::read_u32(Bytes{0x80, 0x80, 0x80, 0x80, 0x80}, at).has_value());
}

TEST(abc_a_sprite_asset_class_is_compiled_as_the_titles_own_are) {
  abc::Abc made;
  REQUIRE(made.sprite_asset("platform_keys.input_icons.Main_Button_33").has_value());
  const std::optional<Bytes> body = std::move(made).do_abc();
  REQUIRE(body.has_value());
  // Lazily initialised, unnamed, then version 46.16.
  REQUIRE(body->size() >= 9);
  CHECK((Bytes(body->begin(), body->begin() + 9) == Bytes{1, 0, 0, 0, 0, 16, 0, 46, 0}));
  // The class initialiser and constructor bodies, with their stack, locals
  // and scope depths as the title's icon movie has them.
  CHECK(at(*body, {1, 1, 9, 10, 3, 0xD0, 0x30, 0x47}).has_value());
  CHECK(at(*body, {1, 1, 10, 11, 6, 0xD0, 0x30, 0xD0, 0x49, 0x00, 0x47}).has_value());
  // The script: depth 1 to 9, the seven ancestors pushed and popped.
  const std::optional<usize> script = at(*body, {2, 1, 1, 9});
  REQUIRE(script.has_value());
  const auto code = std::span<const u8>(*body).subspan(*script + 5);
  CHECK(std::ranges::count(code, u8{0x30}) >= 8);
  CHECK(at(*body, {0x1D, 0x1D, 0x1D, 0x1D, 0x1D, 0x1D, 0x1D}).has_value());
}

TEST(abc_replacing_an_asset_class_preserves_other_namespaces_and_the_abc_program) {
  abc::Abc made;
  for (int i = 0; i < 150; ++i)
    REQUIRE(made.sprite_asset(std::format("platform_xbsx.input_icons.Main_Button_{}", i)).has_value());
  REQUIRE(made.sprite_asset("unrelated.input_icons.Main_Button_30").has_value());
  const std::optional<Bytes> original = std::move(made).do_abc();
  REQUIRE(original.has_value());
  const std::span<const u8> selected[] = {bytes_of("platform_xbsx.input_icons.Main_Button_30")};
  const std::optional<Bytes> renamed = abc::rename_asset_classes(*original, selected);
  REQUIRE(renamed.has_value());
  const auto [before, tail] = qnames(*original);
  const auto [after, new_tail] = qnames(*renamed);
  // Methods, class traits and bytecode keep their pool indices.
  CHECK(std::ranges::equal(tail, new_tail));
  REQUIRE(before.size() == after.size());
  for (usize i = 0; i < before.size(); ++i) {
    CHECK(before[i].first == after[i].first);
    const bool moved = before[i].first == "platform_xbsx.input_icons" && before[i].second == "Main_Button_30";
    CHECK(after[i].second == (moved ? std::string("LarpStored_Main_Button_30") : before[i].second));
  }
  CHECK(std::ranges::find(after, std::pair<std::string, std::string>("unrelated.input_icons", "Main_Button_30")) !=
        after.end());
  const std::span<const u8> absent[] = {bytes_of("absent.Main_Button_30")};
  CHECK(abc::rename_asset_classes(*original, absent) == original);
}

TEST(abc_malformed_or_unsupported_abc_pools_are_not_rewritten) {
  const std::span<const u8> selected[] = {bytes_of("platform_xbsx.input_icons.Main_Button_30")};
  for (const Bytes& body : {Bytes{}, Bytes(8, 0), Bytes{0, 0, 0, 0, 0, 17, 0, 46, 0},
                            Bytes{0, 0, 0, 0, 0, 16, 0, 46, 0, 255, 255, 255, 255, 255}}) {
    CHECK(!abc::rename_asset_classes(body, selected).has_value());
  }
  abc::Abc made;
  REQUIRE(made.sprite_asset("platform_xbsx.input_icons.Main_Button_30").has_value());
  const std::optional<Bytes> good = std::move(made).do_abc();
  REQUIRE(good.has_value());
  const usize pool_end = good->size() - qnames(*good).second.size();
  for (usize end = 0; end < pool_end; ++end) {
    const bool refused = !abc::rename_asset_classes(std::span<const u8>(*good).first(end), selected).has_value();
    if (!refused) std::printf("  cut at %zu\n", end);
    CHECK(refused);
  }
}

TEST(abc_int_and_uint_pool_entries_may_use_the_full_32_bits) {
  // Int entries are s32 and uint entries u32 (only the counts are u30), so
  // -1 and 2^30 are ordinary pool values. The writer emits empty int, uint
  // and double pools; one entry is spliced into each of the first two.
  abc::Abc made;
  REQUIRE(made.sprite_asset("platform_xbsx.input_icons.Main_Button_30").has_value());
  const std::optional<Bytes> good = std::move(made).do_abc();
  REQUIRE(good.has_value() && good->size() > 12);
  // Empty int, uint and double pool counts.
  CHECK((Bytes(good->begin() + 9, good->begin() + 12) == Bytes{0, 0, 0}));
  Bytes body(good->begin(), good->begin() + 9);
  for (const int b : {2, 0xFF, 0xFF, 0xFF, 0xFF, 0x0F, 2, 0x80, 0x80, 0x80, 0x80, 0x04, 0})
    body.push_back(static_cast<u8>(b));
  body.insert(body.end(), good->begin() + 12, good->end());
  // A pool walk that renames nothing still succeeds, unchanged.
  const std::span<const u8> absent[] = {bytes_of("absent.Main_Button_30")};
  CHECK(abc::rename_asset_classes(body, absent) == std::optional<Bytes>(body));
  // Int -1 and uint 2^30 entries do not make the pool unreadable.
  const std::span<const u8> selected[] = {bytes_of("platform_xbsx.input_icons.Main_Button_30")};
  const std::optional<Bytes> renamed = abc::rename_asset_classes(body, selected);
  REQUIRE(renamed.has_value());
  // The selected class was renamed.
  const std::string_view stored = "LarpStored_Main_Button_30";
  CHECK(!std::ranges::search(*renamed, bytes_of(stored)).empty());
}

TEST(abc_a_class_without_ancestry_is_refused) {
  abc::Abc made;
  const u32 name = made.qname("p", "C");
  CHECK(!made.define_class(name, {}, abc::Body{}, {}, {}));
  CHECK(!made.class_name("NoPackage").has_value());
}
