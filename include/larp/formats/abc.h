// A small writer of AS3 bytecode (ABC, as a `DoABC` tag of a UI movie
// carries it): enough to define classes with slots, methods and
// constructors, whose code the caller assembles with Code (port of
// larp-formats abc.rs, upstream larp #3135).
//
// Every name is a QName in a package namespace; methods take untyped
// parameters and return untyped values. Scope depths follow the way the
// title's own movies have their classes compiled: a class whose ancestry
// (outermost first, its own base last) is `k` classes long has its class
// initialiser start at depth `k + 2` and its constructor and methods at
// `k + 3`, each pushing one scope; the script that defines it starts at 1
// and pushes the global object and each ancestor.
#pragma once

#include <array>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include "larp/core/base.h"

namespace larp::abc {

/// An ABC variable-length unsigned integer.
void put_u30(std::vector<u8>& out, u32 value);

/// The U30 at `at` of `bytes`, `at` moved past it; nullopt when it runs past
/// the end or sets a bit above the 30-bit limit (upstream larp #5575).
[[nodiscard]] std::optional<u32> read_u30(std::span<const u8> bytes, usize& at);

/// The variable-length 32-bit value at `at` of `bytes`, as ABC int and uint
/// pool entries are, `at` moved past it; nullopt when it runs past the end
/// or does not fit 32 bits (upstream larp #6039).
[[nodiscard]] std::optional<u32> read_u32(std::span<const u8> bytes, usize& at);

/// `body` (a `DoABC` tag body of ABC 46.16) with each package-qualified
/// QName of `names` (full names, `package.Name`) renamed `LarpStored_Name`.
/// Only the local name changes; all other multinames, pool indices and
/// bytecode remain intact. This frees an asset class name for a live
/// replacement without changing unrelated classes that share the same
/// local-name string (upstream larp #5365). `body` itself when no name is
/// found; nullopt when its pools cannot be read.
[[nodiscard]] std::optional<std::vector<u8>> rename_asset_classes(std::span<const u8> body,
                                                                  std::span<const std::span<const u8>> names);

/// A method body's instructions, by their AVM2 opcode.
class Code {
 public:
  Code& getlocal(u8 index);
  Code& setlocal(u8 index);
  Code& pushscope() { return op(0x30); }
  Code& popscope() { return op(0x1D); }
  Code& pushnull() { return op(0x20); }
  Code& pushtrue() { return op(0x26); }
  Code& pushfalse() { return op(0x27); }
  Code& pushbyte(u8 value);
  /// `string` is a string pool index (Abc::string).
  Code& pushstring(u32 string) { return op_u30(0x2C, string); }
  Code& not_() { return op(0x96); }
  Code& bitand_() { return op(0xA8); }
  Code& convert_b() { return op(0x76); }
  Code& strictequals() { return op(0xAC); }
  Code& returnvoid() { return op(0x47); }
  Code& constructsuper(u32 arguments) { return op_u30(0x49, arguments); }
  Code& construct(u32 arguments) { return op_u30(0x42, arguments); }
  /// The multinames are pool indices (Abc::qname) from here on.
  Code& getlex(u32 name) { return op_u30(0x60, name); }
  Code& findpropstrict(u32 name) { return op_u30(0x5D, name); }
  Code& getproperty(u32 name) { return op_u30(0x66, name); }
  Code& setproperty(u32 name) { return op_u30(0x61, name); }
  Code& initproperty(u32 name) { return op_u30(0x68, name); }
  Code& callproperty(u32 name, u32 arguments) { return op_u30_u30(0x46, name, arguments); }
  Code& callpropvoid(u32 name, u32 arguments) { return op_u30_u30(0x4F, name, arguments); }
  Code& newclass(u32 class_index) { return op_u30(0x58, class_index); }

  [[nodiscard]] const std::vector<u8>& bytes() const noexcept { return bytes_; }

 private:
  Code& op(u8 opcode);
  Code& op_u30(u8 opcode, u32 value);
  Code& op_u30_u30(u8 opcode, u32 first, u32 second);

  std::vector<u8> bytes_;
};

/// A constructor or method for Abc::define_class: how many parameters it
/// takes, the most values it stacks, how many locals it uses (`this`, the
/// parameters and any more), and its code.
struct Body {
  u32 parameters = 0;
  u32 max_stack = 0;
  u32 locals = 0;
  Code code;
};

/// A class's ancestor or other name, by package and name.
using Named = std::pair<std::string_view, std::string_view>;

/// The ancestry of a Flex `SpriteAsset`, outermost first: (package, name).
inline constexpr std::array<Named, 7> SPRITE_ASSET_ANCESTRY = {{
    {"", "Object"},
    {"flash.events", "EventDispatcher"},
    {"flash.display", "DisplayObject"},
    {"flash.display", "InteractiveObject"},
    {"flash.display", "DisplayObjectContainer"},
    {"flash.display", "Sprite"},
    {"mx.core", "SpriteAsset"},
}};

/// An ABC file being made.
class Abc {
 public:
  /// The string pool index of `text`.
  u32 string(std::span<const u8> text);
  u32 string(std::string_view text);

  /// The multiname index of `name` in the package namespace `package` (""
  /// for the public one).
  u32 qname(std::string_view package, std::string_view name);

  /// The multiname index of a full class name `package.Name`; nullopt when
  /// it has no package.
  std::optional<u32> class_name(std::string_view full);

  /// Defines the class `name` (a multiname) extending `ancestry`'s last
  /// class, with `ancestry` its whole ancestry, outermost first (each a
  /// multiname, as the script pushes them on the scope chain). `slots` are
  /// untyped instance slots; `methods` are instance methods, by name. The
  /// class initialiser does nothing. false when `ancestry` is empty.
  bool define_class(u32 name, std::span<const u32> ancestry, Body constructor, std::span<const u32> slots,
                    std::vector<std::pair<u32, Body>> methods);

  /// The `DoABC` tag body (lazily initialised, unnamed): one script per
  /// class, each defining its class in slot 1 of its global object.
  [[nodiscard]] std::optional<std::vector<u8>> do_abc() &&;

  /// The multinames of `ancestry`'s classes.
  std::vector<u32> ancestry(std::span<const Named> ancestry);

  /// Defines `full` (`package.Name`) as an empty sealed subclass of
  /// `mx.core.SpriteAsset`, the way the title's icon movie defines its own
  /// sprite classes: the same code, scope depths and stack sizes. The
  /// superclass is looked up when the class is first used, so the movie must
  /// define `mx.core.SpriteAsset` itself.
  std::optional<u32> sprite_asset(std::string_view full);

 private:
  struct Method {
    u32 parameters = 0;
    u32 max_stack = 0;
    u32 locals = 0;
    u32 init_scope = 0;
    std::vector<u8> code;
  };
  struct Class {
    u32 name = 0;
    u32 base = 0;
    std::vector<u32> ancestry;
    u32 constructor = 0;
    u32 class_init = 0;
    std::vector<u32> slots;
    std::vector<std::pair<u32, u32>> methods;
  };

  u32 method(Body body, u32 init_scope);

  std::vector<std::vector<u8>> strings_;
  std::vector<u32> namespaces_;
  std::vector<std::pair<u32, u32>> multinames_;
  std::vector<Method> methods_;
  std::vector<Class> classes_;
};

}  // namespace larp::abc
