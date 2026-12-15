// AS3 bytecode (larp/formats/abc.h): the tests of larp-formats abc.rs
// (upstream larp #3135).
#include <algorithm>
#include <initializer_list>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "check.h"
#include "larp/formats/abc.h"

using namespace larp;

namespace {

using Bytes = std::vector<u8>;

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

TEST(abc_a_class_without_ancestry_is_refused) {
  abc::Abc made;
  const u32 name = made.qname("p", "C");
  CHECK(!made.define_class(name, {}, abc::Body{}, {}, {}));
  CHECK(!made.class_name("NoPackage").has_value());
}
