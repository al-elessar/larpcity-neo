// A small writer of AS3 bytecode, and the renaming of asset classes in a
// written one (port of larp-formats abc.rs, upstream larp #3135 and #5365);
// see abc.h.
#include "larp/formats/abc.h"

#include <algorithm>
#include <limits>

namespace larp::abc {
namespace {

template <class T>
u32 index_of(std::vector<T>& entries, T entry) {
  auto at = std::ranges::find(entries, entry);
  if (at == entries.end()) {
    entries.push_back(std::move(entry));
    at = entries.end() - 1;
  }
  // Pool entry 0 is implied.
  return static_cast<u32>(at - entries.begin()) + 1;
}

/// `value` as a u32; nullopt when it does not fit.
std::optional<u32> to_u32(usize value) {
  if (value > std::numeric_limits<u32>::max()) return std::nullopt;
  return static_cast<u32>(value);
}

}  // namespace

void put_u30(std::vector<u8>& out, u32 value) {
  for (;;) {
    const u8 byte = static_cast<u8>(value & 0x7F);
    value >>= 7;
    if (value == 0) {
      out.push_back(byte);
      return;
    }
    out.push_back(static_cast<u8>(byte | 0x80));
  }
}

std::optional<u32> read_u30(std::span<const u8> bytes, usize& at) {
  const std::optional<u32> value = read_u32(bytes, at);
  if (!value || *value > 0x3FFF'FFFF) return std::nullopt;
  return value;
}

std::optional<u32> read_u32(std::span<const u8> bytes, usize& at) {
  u32 value = 0;
  for (u32 shift = 0; shift < 35; shift += 7) {
    if (at >= bytes.size()) return std::nullopt;
    const u8 byte = bytes[at++];
    if (shift == 28 && (byte & 0xF0) != 0) return std::nullopt;
    value |= static_cast<u32>(byte & 0x7F) << shift;
    if ((byte & 0x80) == 0) return value;
  }
  return std::nullopt;
}

std::optional<std::vector<u8>> rename_asset_classes(std::span<const u8> body,
                                                    std::span<const std::span<const u8>> names) {
  const auto uint = [&body](usize& at) { return read_u30(body, at); };
  // What is left of the body from `at` on, none past its end.
  const auto left = [&body](usize at) -> usize { return at < body.size() ? body.size() - at : 0; };
  if (body.size() < 4) return std::nullopt;
  const std::span<const u8> after_flags = body.subspan(4);
  const auto nul = std::ranges::find(after_flags, u8{0});
  if (nul == after_flags.end()) return std::nullopt;
  usize at = 4 + static_cast<usize>(nul - after_flags.begin()) + 1;
  // ABC 46.16, used by these AS3 movies.
  constexpr std::array<u8, 4> kVersion = {16, 0, 46, 0};
  if (left(at) < 4 || !std::ranges::equal(body.subspan(at, 4), kVersion)) return std::nullopt;
  at += 4;
  // The int and uint pools: u30 counts, 32-bit entries.
  for (int pool = 0; pool < 2; ++pool) {
    const std::optional<u32> count = uint(at);
    if (!count || *count > left(at) + 1) return std::nullopt;
    for (u32 i = 1; i < *count; ++i) {
      if (!read_u32(body, at)) return std::nullopt;
    }
  }
  const std::optional<u32> doubles_count = uint(at);
  if (!doubles_count) return std::nullopt;
  const usize doubles = *doubles_count == 0 ? 0 : *doubles_count - 1;
  if (doubles > (std::numeric_limits<usize>::max() - at) / 8) return std::nullopt;
  at += doubles * 8;
  if (at > body.size()) return std::nullopt;
  const usize pool_start = at;
  const std::optional<u32> string_count = uint(at);
  if (!string_count || *string_count > left(at) + 1) return std::nullopt;
  std::vector<std::vector<u8>> strings = {{}};
  for (u32 i = 1; i < *string_count; ++i) {
    const std::optional<u32> len = uint(at);
    if (!len || *len > left(at)) return std::nullopt;
    strings.emplace_back(body.begin() + static_cast<std::ptrdiff_t>(at),
                         body.begin() + static_cast<std::ptrdiff_t>(at + *len));
    at += *len;
  }
  const usize pool_end = at;
  const std::optional<u32> namespace_count = uint(at);
  if (!namespace_count || *namespace_count > left(at) + 1) return std::nullopt;
  std::vector<u32> namespaces = {0};
  for (u32 i = 1; i < *namespace_count; ++i) {
    if (at >= body.size()) return std::nullopt;
    const u8 kind = body[at];
    if (kind != 0x05 && kind != 0x08 && (kind < 0x16 || kind > 0x1A)) return std::nullopt;
    ++at;
    const std::optional<u32> name = uint(at);
    if (!name) return std::nullopt;
    namespaces.push_back(*name);
  }
  const std::optional<u32> set_count = uint(at);
  if (!set_count || *set_count > left(at) + 1) return std::nullopt;
  for (u32 i = 1; i < *set_count; ++i) {
    const std::optional<u32> count = uint(at);
    if (!count || *count > left(at)) return std::nullopt;
    for (u32 k = 0; k < *count; ++k) {
      if (!uint(at)) return std::nullopt;
    }
  }
  const usize multinames_start = at;
  const std::optional<u32> multiname_count = uint(at);
  if (!multiname_count || *multiname_count > left(at) + 1) return std::nullopt;
  std::vector<u8> multinames;
  put_u30(multinames, *multiname_count);
  bool changed = false;
  for (u32 i = 1; i < *multiname_count; ++i) {
    const usize start = at;
    if (at >= body.size()) return std::nullopt;
    const u8 kind = body[at++];
    if (kind == 0x07 || kind == 0x0D) {
      const std::optional<u32> ns = uint(at);
      const std::optional<u32> name = uint(at);
      if (!ns || !name || *ns >= namespaces.size() || namespaces[*ns] >= strings.size() || *name >= strings.size())
        return std::nullopt;
      const std::vector<u8>& package = strings[namespaces[*ns]];
      const std::vector<u8> local = strings[*name];
      const bool selected = std::ranges::any_of(names, [&](std::span<const u8> full) {
        return full.size() == package.size() + 1 + local.size() && std::ranges::equal(full.first(package.size()), package) &&
               full[package.size()] == '.' && std::ranges::equal(full.subspan(package.size() + 1), local);
      });
      multinames.push_back(kind);
      put_u30(multinames, *ns);
      if (selected) {
        constexpr std::string_view kPrefix = "LarpStored_";
        std::vector<u8> renamed(kPrefix.begin(), kPrefix.end());
        renamed.insert(renamed.end(), local.begin(), local.end());
        put_u30(multinames, index_of(strings, std::move(renamed)) - 1);
        changed = true;
      } else {
        put_u30(multinames, *name);
      }
    } else {
      u32 fields = 0;
      switch (kind) {
        case 0x0F:
        case 0x10:
        case 0x1B:
        case 0x1C: fields = 1; break;
        case 0x09:
        case 0x0E: fields = 2; break;
        case 0x11:
        case 0x12: fields = 0; break;
        case 0x1D: {
          if (!uint(at)) return std::nullopt;
          const std::optional<u32> args = uint(at);
          if (!args || *args > left(at)) return std::nullopt;
          for (u32 k = 0; k < *args; ++k) {
            if (!uint(at)) return std::nullopt;
          }
          break;
        }
        default: return std::nullopt;
      }
      for (u32 k = 0; k < fields; ++k) {
        if (!uint(at)) return std::nullopt;
      }
      multinames.insert(multinames.end(), body.begin() + static_cast<std::ptrdiff_t>(start),
                        body.begin() + static_cast<std::ptrdiff_t>(at));
    }
  }
  if (!changed) return std::vector<u8>(body.begin(), body.end());
  std::vector<u8> out(body.begin(), body.begin() + static_cast<std::ptrdiff_t>(pool_start));
  const std::optional<u32> strings_len = to_u32(strings.size());
  if (!strings_len) return std::nullopt;
  put_u30(out, *strings_len);
  for (usize i = 1; i < strings.size(); ++i) {
    const std::optional<u32> len = to_u32(strings[i].size());
    if (!len) return std::nullopt;
    put_u30(out, *len);
    out.insert(out.end(), strings[i].begin(), strings[i].end());
  }
  out.insert(out.end(), body.begin() + static_cast<std::ptrdiff_t>(pool_end),
             body.begin() + static_cast<std::ptrdiff_t>(multinames_start));
  out.insert(out.end(), multinames.begin(), multinames.end());
  out.insert(out.end(), body.begin() + static_cast<std::ptrdiff_t>(at), body.end());
  return out;
}

Code& Code::op(u8 opcode) {
  bytes_.push_back(opcode);
  return *this;
}

Code& Code::op_u30(u8 opcode, u32 value) {
  bytes_.push_back(opcode);
  put_u30(bytes_, value);
  return *this;
}

Code& Code::op_u30_u30(u8 opcode, u32 first, u32 second) {
  bytes_.push_back(opcode);
  put_u30(bytes_, first);
  put_u30(bytes_, second);
  return *this;
}

Code& Code::getlocal(u8 index) {
  if (index <= 3) return op(static_cast<u8>(0xD0 + index));
  return op_u30(0x62, index);
}

Code& Code::setlocal(u8 index) {
  if (index <= 3) return op(static_cast<u8>(0xD4 + index));
  return op_u30(0x63, index);
}

Code& Code::pushbyte(u8 value) {
  bytes_.push_back(0x24);
  bytes_.push_back(value);
  return *this;
}

u32 Abc::string(std::span<const u8> text) { return index_of(strings_, std::vector<u8>(text.begin(), text.end())); }

u32 Abc::string(std::string_view text) {
  return string(std::span<const u8>(reinterpret_cast<const u8*>(text.data()), text.size()));
}

u32 Abc::qname(std::string_view package, std::string_view name) {
  const u32 package_string = string(package);
  const u32 name_string = string(name);
  const u32 ns = index_of(namespaces_, package_string);
  return index_of(multinames_, std::pair<u32, u32>(ns, name_string));
}

std::optional<u32> Abc::class_name(std::string_view full) {
  const usize dot = full.rfind('.');
  if (dot == std::string_view::npos) return std::nullopt;
  return qname(full.substr(0, dot), full.substr(dot + 1));
}

u32 Abc::method(Body body, u32 init_scope) {
  methods_.push_back(Method{.parameters = body.parameters,
                            .max_stack = body.max_stack,
                            .locals = body.locals,
                            .init_scope = init_scope,
                            .code = body.code.bytes()});
  return static_cast<u32>(methods_.size() - 1);
}

bool Abc::define_class(u32 name, std::span<const u32> ancestry, Body constructor, std::span<const u32> slots,
                       std::vector<std::pair<u32, Body>> methods) {
  if (ancestry.empty()) return false;
  const std::optional<u32> depth = to_u32(ancestry.size());
  if (!depth) return false;
  Code class_init_code;
  class_init_code.getlocal(0).pushscope().returnvoid();
  const u32 class_init =
      method(Body{.parameters = 0, .max_stack = 1, .locals = 1, .code = std::move(class_init_code)}, *depth + 2);
  const u32 constructor_method = method(std::move(constructor), *depth + 3);
  std::vector<std::pair<u32, u32>> class_methods;
  class_methods.reserve(methods.size());
  for (auto& [method_name, body] : methods) class_methods.emplace_back(method_name, method(std::move(body), *depth + 3));
  classes_.push_back(Class{.name = name,
                           .base = ancestry.back(),
                           .ancestry = std::vector<u32>(ancestry.begin(), ancestry.end()),
                           .constructor = constructor_method,
                           .class_init = class_init,
                           .slots = std::vector<u32>(slots.begin(), slots.end()),
                           .methods = std::move(class_methods)});
  return true;
}

std::optional<std::vector<u8>> Abc::do_abc() && {
  // The scripts are methods too: made before the pool is written.
  std::vector<std::pair<u32, u32>> scripts;  // (method, depth)
  scripts.reserve(classes_.size());
  for (usize index = 0; index < classes_.size(); ++index) {
    const u32 name = classes_[index].name;
    const u32 base = classes_[index].base;
    const std::vector<u32> ancestry = classes_[index].ancestry;
    const std::optional<u32> class_index = to_u32(index);
    const std::optional<u32> depth = to_u32(ancestry.size());
    if (!class_index || !depth) return std::nullopt;
    Code code;
    code.getlocal(0).pushscope().findpropstrict(name);
    for (const u32 ancestor : ancestry) code.getlex(ancestor).pushscope();
    code.getlex(base).newclass(*class_index);
    for (usize i = 0; i < ancestry.size(); ++i) code.popscope();
    code.initproperty(name).returnvoid();
    const u32 script = method(Body{.parameters = 0, .max_stack = 2, .locals = 1, .code = std::move(code)}, 1);
    scripts.emplace_back(script, *depth);
  }

  std::vector<u8> abc;
  const auto put = [&abc](usize value) {
    const std::optional<u32> fits = to_u32(value);
    if (fits) put_u30(abc, *fits);
    return fits.has_value();
  };
  // Version 46.16.
  abc.insert(abc.end(), {16, 0, 46, 0});
  // No ints, uints or doubles.
  abc.insert(abc.end(), {0, 0, 0});
  if (!put(strings_.size() + 1)) return std::nullopt;
  for (const std::vector<u8>& text : strings_) {
    if (!put(text.size())) return std::nullopt;
    abc.insert(abc.end(), text.begin(), text.end());
  }
  if (!put(namespaces_.size() + 1)) return std::nullopt;
  for (const u32 name : namespaces_) {
    abc.push_back(0x16);
    put_u30(abc, name);
  }
  // No namespace sets.
  abc.push_back(0);
  if (!put(multinames_.size() + 1)) return std::nullopt;
  for (const auto& [ns, name] : multinames_) {
    abc.push_back(0x07);
    put_u30(abc, ns);
    put_u30(abc, name);
  }
  if (!put(methods_.size())) return std::nullopt;
  for (const Method& m : methods_) {
    // Untyped parameters and return, no name, no flags.
    put_u30(abc, m.parameters);
    abc.push_back(0);
    abc.insert(abc.end(), m.parameters, 0);
    abc.insert(abc.end(), {0, 0});
  }
  // No metadata.
  abc.push_back(0);
  if (!put(classes_.size())) return std::nullopt;
  for (const Class& c : classes_) {
    put_u30(abc, c.name);
    put_u30(abc, c.base);
    // Sealed, no interfaces.
    abc.push_back(0x01);
    abc.push_back(0);
    put_u30(abc, c.constructor);
    if (!put(c.slots.size() + c.methods.size())) return std::nullopt;
    for (const u32 slot : c.slots) {
      // A slot of no type and no value, numbered by the VM.
      put_u30(abc, slot);
      abc.insert(abc.end(), {0, 0, 0, 0});
    }
    for (const auto& [name, m] : c.methods) {
      put_u30(abc, name);
      abc.insert(abc.end(), {1, 0});
      put_u30(abc, m);
    }
  }
  for (const Class& c : classes_) {
    put_u30(abc, c.class_init);
    abc.push_back(0);
  }
  if (!put(classes_.size())) return std::nullopt;
  for (usize index = 0; index < classes_.size(); ++index) {
    put_u30(abc, scripts[index].first);
    // One class trait, in slot 1.
    abc.push_back(1);
    put_u30(abc, classes_[index].name);
    abc.insert(abc.end(), {4, 1});
    put_u30(abc, static_cast<u32>(index));
  }
  if (!put(methods_.size())) return std::nullopt;
  for (usize index = 0; index < methods_.size(); ++index) {
    const Method& m = methods_[index];
    put_u30(abc, static_cast<u32>(index));
    put_u30(abc, m.max_stack);
    put_u30(abc, m.locals);
    put_u30(abc, m.init_scope);
    // A script pushes the global object and each ancestor; any other
    // method pushes one scope.
    const auto script = std::ranges::find_if(scripts, [&](const auto& s) { return s.first == index; });
    put_u30(abc, script != scripts.end() ? script->second + 2 : m.init_scope + 1);
    if (!put(m.code.size())) return std::nullopt;
    abc.insert(abc.end(), m.code.begin(), m.code.end());
    // No exceptions, no traits.
    abc.insert(abc.end(), {0, 0});
  }
  // Lazily initialised (flags 1), unnamed.
  std::vector<u8> body = {1, 0, 0, 0, 0};
  body.insert(body.end(), abc.begin(), abc.end());
  return body;
}

std::vector<u32> Abc::ancestry(std::span<const Named> ancestry) {
  std::vector<u32> names;
  names.reserve(ancestry.size());
  for (const auto& [package, name] : ancestry) names.push_back(qname(package, name));
  return names;
}

std::optional<u32> Abc::sprite_asset(std::string_view full) {
  const std::vector<u32> chain = ancestry(SPRITE_ASSET_ANCESTRY);
  const std::optional<u32> name = class_name(full);
  if (!name) return std::nullopt;
  Code code;
  code.getlocal(0).pushscope().getlocal(0).constructsuper(0).returnvoid();
  if (!define_class(*name, chain, Body{.parameters = 0, .max_stack = 1, .locals = 1, .code = std::move(code)}, {}, {}))
    return std::nullopt;
  return name;
}

}  // namespace larp::abc
