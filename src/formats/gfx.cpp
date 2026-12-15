// UI movies (port of larp-formats gfx.rs, 06c7b857); see gfx.h.
#include "larp/formats/gfx.h"

#include <algorithm>
#include <bit>
#include <limits>
#include <unordered_map>

#include "larp/formats/abc.h"

namespace larp::gfx {
namespace {

/// A tag header's length field when the real length follows as a `u32`.
constexpr u16 LONG_TAG = 0x3F;
/// `PlaceObject2` flags: the placement changes the character at its depth,
/// and it names a character.
constexpr u8 PLACE_MOVES = 1;
constexpr u8 PLACE_NAMES_CHARACTER = 2;
/// A `PlaceObject2` flag: the placed character is a mask over deeper ones.
constexpr u8 PLACE_CLIPS = 0x40;
/// Style change flags of a shape record.
constexpr u32 MOVE_TO = 0b00001;
constexpr u32 FILL_STYLE_0 = 0b00010;
/// The widest signed field a shape's bounds or a move can have, bits.
constexpr u32 WIDEST_FIELD_BITS = 31;
/// The widest signed delta an edge can have, bits (a 4-bit count plus 2).
constexpr u32 WIDEST_EDGE_BITS = 17;

std::optional<u16> u16_at(std::span<const u8> bytes, usize at) {
  if (at > bytes.size() || bytes.size() - at < 2) return std::nullopt;
  return static_cast<u16>(bytes[at] | (bytes[at + 1] << 8));
}

std::optional<u32> u32_at(std::span<const u8> bytes, usize at) {
  if (at > bytes.size() || bytes.size() - at < 4) return std::nullopt;
  return static_cast<u32>(bytes[at]) | (static_cast<u32>(bytes[at + 1]) << 8) |
         (static_cast<u32>(bytes[at + 2]) << 16) | (static_cast<u32>(bytes[at + 3]) << 24);
}

std::optional<usize> checked_add(usize a, usize b) {
  if (a > std::numeric_limits<usize>::max() - b) return std::nullopt;
  return a + b;
}

std::span<const u8> body_of(std::span<const u8> bytes, const Tag& tag) {
  return bytes.subspan(tag.body_start, tag.body_end - tag.body_start);
}

/// The placements among `tags` of `bytes`, frame by frame. nullopt when a
/// placement's body is too short for its fields.
std::optional<std::vector<Placement>> placements(std::span<const u8> bytes, std::span<const Tag> list) {
  std::vector<Placement> found;
  u16 frame = 0;
  for (const Tag& tag : list) {
    if (tag.body_start > tag.body_end || tag.body_end > bytes.size()) return std::nullopt;
    const std::span<const u8> body = body_of(bytes, tag);
    std::optional<u16> depth;
    Change change;
    switch (tag.code) {
      case SHOW_FRAME:
        if (frame != 0xFFFF) ++frame;
        continue;
      // A character, then a depth.
      case PLACE_OBJECT: {
        const std::optional<u16> character = u16_at(body, 0);
        if (!character) return std::nullopt;
        depth = u16_at(body, 2);
        change = Change::place(*character);
        break;
      }
      // Flags, a depth, then the character when the flags name one.
      case PLACE_OBJECT_2: {
        if (body.empty()) return std::nullopt;
        const u8 flags = body[0];
        const bool moves = (flags & PLACE_MOVES) != 0;
        if ((flags & PLACE_NAMES_CHARACTER) != 0) {
          const std::optional<u16> character = u16_at(body, 3);
          if (!character) return std::nullopt;
          change = moves ? Change::replace(*character)
                         : (flags & PLACE_CLIPS) != 0 ? Change::mask(*character) : Change::place(*character);
        } else {
          change = Change::modify();
        }
        depth = u16_at(body, 1);
        break;
      }
      // Two bytes of flags, then a depth.
      case PLACE_OBJECT_3:
        depth = u16_at(body, 2);
        change = Change::unread();
        break;
      // A character, then a depth; or the depth alone.
      case REMOVE_OBJECT:
        depth = u16_at(body, 2);
        change = Change::remove();
        break;
      case REMOVE_OBJECT_2:
        depth = u16_at(body, 0);
        change = Change::remove();
        break;
      default:
        continue;
    }
    if (!depth) return std::nullopt;
    found.push_back(Placement{.frame = frame, .depth = *depth, .change = change});
  }
  return found;
}

/// A shape's look from the bytes after its id: the bounds (a 5-bit field
/// width, then x min, x max, y min, y max), then the fill styles (a count,
/// `0xFF` and a `u16` for a long one; a solid one is a type 0 and RGBA).
std::optional<ShapeLook> look(std::span<const u8> bytes) {
  if (bytes.empty()) return std::nullopt;
  const u32 width = static_cast<u32>(bytes[0] >> 3);
  const auto field = [&](u32 index) -> std::optional<i32> {
    const u32 start = 5 + index * width;
    u32 value = 0;
    for (u32 bit = start; bit < start + width; ++bit) {
      const usize byte = bit / 8;
      if (byte >= bytes.size()) return std::nullopt;
      value = (value << 1) | static_cast<u32>((bytes[byte] >> (7 - bit % 8)) & 1);
    }
    // Sign-extended from the field's top bit; a field of no bits is 0.
    const u32 unused = 32 - std::max<u32>(width, 1);
    return static_cast<i32>(value << unused) >> unused;
  };
  const std::optional<i32> left = field(0), right = field(1), top = field(2), bottom = field(3);
  if (!left || !right || !top || !bottom) return std::nullopt;
  usize at = (5 + 4 * width + 7) / 8;
  if (at >= bytes.size()) return std::nullopt;
  u16 count = bytes[at];
  if (count == 0xFF) {
    at += 2;
    const std::optional<u16> wide = u16_at(bytes, at - 1);
    if (!wide) return std::nullopt;
    count = *wide;
  }
  std::optional<std::array<u8, 4>> rgba;
  if (count >= 1 && at + 1 < bytes.size() && bytes[at + 1] == 0) {
    if (at + 2 > bytes.size() || bytes.size() - (at + 2) < 4) return std::nullopt;
    rgba = std::array<u8, 4>{bytes[at + 2], bytes[at + 3], bytes[at + 4], bytes[at + 5]};
  }
  return ShapeLook{.low = Point{*left, *top}, .high = Point{*right, *bottom}, .rgba = rgba};
}

/// Bits written most significant first.
struct Bits {
  std::vector<u8> bytes;
  /// Bits still free in the last byte.
  u32 free = 0;

  void put(u32 value, u32 count) {
    for (u32 bit = count; bit-- > 0;) {
      if (free == 0) {
        bytes.push_back(0);
        free = 8;
      }
      --free;
      if (!bytes.empty()) bytes.back() = static_cast<u8>(bytes.back() | (((value >> bit) & 1) << free));
    }
  }

  void put_signed(i32 value, u32 count) { put(static_cast<u32>(value), count); }
};

/// The bits a signed field needs to hold every value.
u32 field_bits(std::span<const i32> values) {
  if (values.empty()) return 1;
  u32 most = 0;
  for (const i32 value : values) {
    most = std::max(most, 33 - static_cast<u32>(std::countl_zero(static_cast<u32>(value ^ (value >> 31)))));
  }
  return most;
}

std::optional<std::array<i32, 2>> delta(Point from, Point to) {
  const i64 dx = static_cast<i64>(to.x) - from.x;
  const i64 dy = static_cast<i64>(to.y) - from.y;
  const i64 low = std::numeric_limits<i32>::min(), high = std::numeric_limits<i32>::max();
  if (dx < low || dx > high || dy < low || dy > high) return std::nullopt;
  return std::array<i32, 2>{static_cast<i32>(dx), static_cast<i32>(dy)};
}

}  // namespace

std::optional<std::vector<Tag>> tags(std::span<const u8> bytes, usize start, usize end) {
  if (start > end || end > bytes.size()) return std::nullopt;
  std::vector<Tag> found;
  usize at = start;
  bool ended = false;
  while (at < end) {
    const std::optional<u16> head = u16_at(bytes, at);
    if (!head) return std::nullopt;
    const u16 code = static_cast<u16>(*head >> 6);
    usize body = 0;
    usize len = 0;
    if ((*head & LONG_TAG) == LONG_TAG) {
      const std::optional<u32> wide = u32_at(bytes, at + 2);
      if (!wide) return std::nullopt;
      body = at + 6;
      len = *wide;
    } else {
      body = at + 2;
      len = static_cast<usize>(*head & LONG_TAG);
    }
    const std::optional<usize> tag_end = checked_add(body, len);
    if (!tag_end || *tag_end > end) return std::nullopt;
    found.push_back(Tag{.code = code, .start = at, .body_start = body, .body_end = *tag_end});
    if (code == END) {
      if (body != *tag_end) return std::nullopt;
      ended = true;
      break;
    }
    at = *tag_end;
  }
  if (!ended) return std::nullopt;
  return found;
}

bool names_movie(std::span<const u8, HEADER_BYTES> header, usize len) noexcept {
  if (header[0] != 'G' || header[1] != 'F' || header[2] != 'X') return false;
  const u32 length = static_cast<u32>(header[4]) | (static_cast<u32>(header[5]) << 8) |
                     (static_cast<u32>(header[6]) << 16) | (static_cast<u32>(header[7]) << 24);
  return static_cast<usize>(length) == len;
}

std::optional<Movie> Movie::parse(std::span<const u8> bytes) {
  if (bytes.size() < HEADER_BYTES || !names_movie(bytes.first<HEADER_BYTES>(), bytes.size())) return std::nullopt;
  // The frame rectangle: a 5-bit field width, then four fields; the frame
  // rate and the frame count follow it.
  if (bytes.size() < 9) return std::nullopt;
  const usize field_width = static_cast<usize>(bytes[8] >> 3);
  const usize first = 8 + (5 + 4 * field_width + 7) / 8 + 4;
  std::optional<std::vector<Tag>> list = gfx::tags(bytes, first, bytes.size());
  if (!list) return std::nullopt;
  Movie movie;
  movie.bytes_ = bytes;
  movie.first_ = first;
  movie.tags_ = std::move(*list);
  for (const Tag& tag : movie.tags_) {
    if (tag.code != DEFINE_SHAPE_3) continue;
    if (const std::optional<u16> id = u16_at(body_of(bytes, tag), 0)) ++movie.shape_counts_[*id];
  }
  return movie;
}

std::optional<ShapeLook> Movie::shape_look(u16 id) const {
  const auto count = shape_counts_.find(id);
  if (count == shape_counts_.end() || count->second != 1) return std::nullopt;
  for (const Tag& tag : tags_) {
    if (tag.code != DEFINE_SHAPE_3) continue;
    const std::span<const u8> body = body_of(bytes_, tag);
    if (u16_at(body, 0) == std::optional<u16>(id)) return look(body.subspan(2));
  }
  return std::nullopt;
}

bool Movie::defines_buttons() const noexcept {
  return std::ranges::any_of(tags_,
                             [](const Tag& tag) { return tag.code == DEFINE_BUTTON || tag.code == DEFINE_BUTTON_2; });
}

std::optional<std::vector<Placement>> Movie::timeline() const { return placements(bytes_, tags_); }

std::optional<std::vector<Sprite>> Movie::sprites() const {
  std::vector<Sprite> found;
  for (const Tag& tag : tags_) {
    if (tag.code != DEFINE_SPRITE) continue;
    const std::span<const u8> body = body_of(bytes_, tag);
    const std::optional<std::vector<Tag>> own = gfx::tags(body, 4, body.size());
    if (!own) return std::nullopt;
    const std::optional<u16> id = u16_at(body, 0);
    if (!id) return std::nullopt;
    std::optional<std::vector<Placement>> placed = placements(body, *own);
    if (!placed) return std::nullopt;
    found.push_back(Sprite{.id = *id, .placements = std::move(*placed)});
  }
  return found;
}

namespace {

/// A table of a count, then a character id and a NUL-ended name each, as
/// `SymbolClass`, `ExportAssets` and (after their URL) the imports hold
/// them; the names without their NUL. nullopt when the table is cut short.
std::optional<std::vector<std::pair<u16, std::span<const u8>>>> name_table(std::span<const u8> body) {
  std::vector<std::pair<u16, std::span<const u8>>> found;
  const std::optional<u16> count = u16_at(body, 0);
  if (!count) return std::nullopt;
  std::span<const u8> rest = body.subspan(2);
  for (u16 i = 0; i < *count; ++i) {
    const std::optional<u16> id = u16_at(rest, 0);
    if (!id) return std::nullopt;
    const std::span<const u8> named = rest.subspan(2);
    const auto nul = std::ranges::find(named, u8{0});
    if (nul == named.end()) return std::nullopt;
    const usize end = static_cast<usize>(nul - named.begin());
    found.emplace_back(*id, named.first(end));
    rest = named.subspan(end + 1);
  }
  return found;
}

}  // namespace

std::optional<std::vector<std::pair<u16, std::span<const u8>>>> Movie::classes() const {
  std::vector<std::pair<u16, std::span<const u8>>> found;
  for (const Tag& tag : tags_) {
    if (tag.code != SYMBOL_CLASS) continue;
    const auto table = name_table(body_of(bytes_, tag));
    if (!table) return std::nullopt;
    found.insert(found.end(), table->begin(), table->end());
  }
  return found;
}

std::optional<std::vector<u8>> Movie::replace_shapes(std::span<const ShapeBody> bodies) const {
  std::unordered_map<u16, const ShapeBody*> by_id;
  by_id.reserve(bodies.size());
  for (const ShapeBody& body : bodies) {
    const auto count = shape_counts_.find(body.id);
    if (count == shape_counts_.end() || count->second != 1) return std::nullopt;
    if (!by_id.emplace(body.id, &body).second) return std::nullopt;
  }
  std::vector<u8> out;
  out.reserve(bytes_.size());
  if (first_ > bytes_.size()) return std::nullopt;
  out.insert(out.end(), bytes_.begin(), bytes_.begin() + static_cast<std::ptrdiff_t>(first_));
  const auto put_u32 = [&out](u32 value) {
    for (int shift = 0; shift < 32; shift += 8) out.push_back(static_cast<u8>(value >> shift));
  };
  for (const Tag& tag : tags_) {
    const ShapeBody* replacement = nullptr;
    if (tag.code == DEFINE_SHAPE_3) {
      if (const std::optional<u16> id = u16_at(body_of(bytes_, tag), 0)) {
        if (const auto found = by_id.find(*id); found != by_id.end()) replacement = found->second;
      }
    }
    if (replacement != nullptr) {
      const u16 head = static_cast<u16>((DEFINE_SHAPE_3 << 6) | LONG_TAG);
      out.push_back(static_cast<u8>(head));
      out.push_back(static_cast<u8>(head >> 8));
      if (replacement->bytes.size() > std::numeric_limits<u32>::max()) return std::nullopt;
      put_u32(static_cast<u32>(replacement->bytes.size()));
      out.insert(out.end(), replacement->bytes.begin(), replacement->bytes.end());
    } else {
      out.insert(out.end(), bytes_.begin() + static_cast<std::ptrdiff_t>(tag.start),
                 bytes_.begin() + static_cast<std::ptrdiff_t>(tag.body_end));
    }
  }
  if (out.size() > std::numeric_limits<u32>::max() || out.size() < 8) return std::nullopt;
  const u32 len = static_cast<u32>(out.size());
  for (usize i = 0; i < 4; ++i) out[4 + i] = static_cast<u8>(len >> (8 * i));
  return out;
}

namespace {

/// A whole tag: its header, long when the body needs it, then `body`.
std::optional<std::vector<u8>> tag_bytes(u16 code, std::span<const u8> body) {
  if (body.size() > std::numeric_limits<u32>::max()) return std::nullopt;
  std::vector<u8> out;
  out.reserve(body.size() + 6);
  if (body.size() < LONG_TAG) {
    const u16 head = static_cast<u16>((code << 6) | static_cast<u16>(body.size()));
    out.push_back(static_cast<u8>(head));
    out.push_back(static_cast<u8>(head >> 8));
  } else {
    const u16 head = static_cast<u16>((code << 6) | LONG_TAG);
    out.push_back(static_cast<u8>(head));
    out.push_back(static_cast<u8>(head >> 8));
    for (int shift = 0; shift < 32; shift += 8) out.push_back(static_cast<u8>(body.size() >> shift));
  }
  out.insert(out.end(), body.begin(), body.end());
  return out;
}

void append(std::vector<u8>& out, std::span<const u8> bytes) { out.insert(out.end(), bytes.begin(), bytes.end()); }

void put_u16(std::span<u8> bytes, usize at, u16 value) {
  bytes[at] = static_cast<u8>(value);
  bytes[at + 1] = static_cast<u8>(value >> 8);
}

}  // namespace

std::optional<std::span<const u8>> Movie::defined(u16 code, u16 id) const {
  std::optional<std::span<const u8>> found;
  for (const Tag& tag : tags_) {
    if (tag.code != code) continue;
    const std::span<const u8> body = body_of(bytes_, tag);
    if (u16_at(body, 0) != std::optional<u16>(id)) continue;
    if (found) return std::nullopt;
    found = body;
  }
  return found;
}

std::optional<u16> Movie::highest_character() const {
  u16 highest = 0;
  for (const Tag& tag : tags_) {
    if (std::ranges::find(DEFINES, tag.code) == DEFINES.end()) continue;
    if (const std::optional<u16> id = u16_at(body_of(bytes_, tag), 0)) highest = std::max(highest, *id);
  }
  for (const Tag& tag : tags_) {
    std::span<const u8> table = body_of(bytes_, tag);
    switch (tag.code) {
      case SYMBOL_CLASS:
      case EXPORT_ASSETS: break;
      // A URL, then (for the second form) two reserved bytes.
      case IMPORT_ASSETS:
      case IMPORT_ASSETS_2: {
        const auto nul = std::ranges::find(table, u8{0});
        if (nul == table.end()) return std::nullopt;
        const usize url = static_cast<usize>(nul - table.begin()) + 1;
        const usize skip = url + (tag.code == IMPORT_ASSETS_2 ? 2 : 0);
        if (skip > table.size()) return std::nullopt;
        table = table.subspan(skip);
        break;
      }
      default: continue;
    }
    const auto named = name_table(table);
    if (!named) return std::nullopt;
    for (const auto& [id, name] : *named) highest = std::max(highest, id);
  }
  return highest;
}

std::optional<std::vector<u8>> Movie::with_sprite_copies(std::span<const SpriteCopy> copies, std::span<const u8> abc,
                                                         std::span<const std::span<const u8>> live_classes) const {
  const std::optional<u16> highest = highest_character();
  if (!highest || *highest == 0xFFFF) return std::nullopt;
  // The next id to give. As upstream, the last id (0xFFFF) is never given:
  // giving one needs the one after it to exist.
  u32 next = static_cast<u32>(*highest) + 1;
  const auto take = [&next]() -> std::optional<u16> {
    if (next >= 0xFFFF) return std::nullopt;
    return static_cast<u16>(next++);
  };
  std::vector<u8> added;
  std::vector<std::pair<u16, std::span<const u8>>> names;
  names.reserve(copies.size());
  for (const SpriteCopy& copy : copies) {
    if (copy.from == nullptr) return std::nullopt;
    const Movie& from = *copy.from;
    const std::optional<std::span<const u8>> body = from.defined(DEFINE_SPRITE, copy.sprite);
    if (!body) return std::nullopt;
    std::vector<u8> sprite(body->begin(), body->end());
    std::unordered_map<u16, u16> renamed;
    const std::optional<std::vector<Tag>> own = gfx::tags(*body, 4, body->size());
    if (!own) return std::nullopt;
    for (const Tag& tag : *own) {
      // The character is read from the placement's own body, as placements()
      // reads it, never from the tag after it (upstream larp #5332).
      const std::span<const u8> placed = body_of(*body, tag);
      usize field = 0;
      switch (tag.code) {
        case PLACE_OBJECT: field = 0; break;
        case PLACE_OBJECT_2:
          if (placed.empty()) return std::nullopt;
          if ((placed[0] & PLACE_NAMES_CHARACTER) == 0) continue;
          field = 3;
          break;
        case PLACE_OBJECT_3:
        case DEFINE_BUTTON:
        case DEFINE_BUTTON_2: return std::nullopt;
        default: continue;
      }
      const std::optional<u16> shape_id = u16_at(placed, field);
      if (!shape_id) return std::nullopt;
      const usize at = tag.body_start + field;
      u16 fresh = 0;
      if (const auto known = renamed.find(*shape_id); known != renamed.end()) {
        fresh = known->second;
      } else {
        const std::optional<std::span<const u8>> shape_body = from.defined(DEFINE_SHAPE_3, *shape_id);
        if (!shape_body) return std::nullopt;
        const std::optional<u16> id = take();
        if (!id) return std::nullopt;
        std::vector<u8> copied(shape_body->begin(), shape_body->end());
        put_u16(copied, 0, *id);
        const std::optional<std::vector<u8>> whole = tag_bytes(DEFINE_SHAPE_3, copied);
        if (!whole) return std::nullopt;
        append(added, *whole);
        renamed.emplace(*shape_id, *id);
        fresh = *id;
      }
      put_u16(sprite, at, fresh);
    }
    const std::optional<u16> id = take();
    if (!id || sprite.size() < 2) return std::nullopt;
    put_u16(sprite, 0, *id);
    const std::optional<std::vector<u8>> whole = tag_bytes(DEFINE_SPRITE, sprite);
    if (!whole) return std::nullopt;
    append(added, *whole);
    names.emplace_back(*id, copy.class_name);
  }
  if (names.size() > 0xFFFF) return std::nullopt;
  std::vector<u8> table = {static_cast<u8>(names.size()), static_cast<u8>(names.size() >> 8)};
  for (const auto& [id, name] : names) {
    if (std::ranges::find(name, u8{0}) != name.end()) return std::nullopt;
    table.push_back(static_cast<u8>(id));
    table.push_back(static_cast<u8>(id >> 8));
    append(table, name);
    table.push_back(0);
  }
  for (const auto& [code, body] : {std::pair<u16, std::span<const u8>>(EXPORT_ASSETS, table),
                                   std::pair<u16, std::span<const u8>>(DO_ABC, abc),
                                   std::pair<u16, std::span<const u8>>(SYMBOL_CLASS, table)}) {
    const std::optional<std::vector<u8>> whole = tag_bytes(code, body);
    if (!whole) return std::nullopt;
    append(added, *whole);
  }

  // Before the first frame ends; a movie of one frame may not say so.
  auto at = std::ranges::find_if(tags_, [](const Tag& tag) { return tag.code == SHOW_FRAME; });
  if (at == tags_.end()) at = std::ranges::find_if(tags_, [](const Tag& tag) { return tag.code == END; });
  if (at == tags_.end() || at->start > bytes_.size()) return std::nullopt;
  const usize show_frame = at->start;
  std::vector<u8> out;
  out.reserve(bytes_.size() + added.size());
  if (first_ > bytes_.size()) return std::nullopt;
  append(out, bytes_.first(first_));
  std::vector<u8> bindings;
  for (const Tag& tag : tags_) {
    if (tag.start == show_frame) {
      append(out, added);
      append(out, bindings);
      bindings.clear();
    }
    const std::span<const u8> raw = bytes_.subspan(tag.start, tag.body_end - tag.start);
    if (!live_classes.empty() && tag.start < show_frame && (tag.code == EXPORT_ASSETS || tag.code == SYMBOL_CLASS)) {
      append(bindings, raw);
    } else if (!live_classes.empty() && tag.code == DO_ABC) {
      // (Qualified: the parameter `abc` hides the namespace.)
      const std::optional<std::vector<u8>> renamed =
          ::larp::abc::rename_asset_classes(body_of(bytes_, tag), live_classes);
      if (!renamed) return std::nullopt;
      const std::optional<std::vector<u8>> whole = tag_bytes(DO_ABC, *renamed);
      if (!whole) return std::nullopt;
      append(out, *whole);
    } else {
      append(out, raw);
    }
  }
  // Whatever follows the last tag, as it was.
  if (!tags_.empty() && tags_.back().body_end < bytes_.size()) append(out, bytes_.subspan(tags_.back().body_end));
  if (out.size() > std::numeric_limits<u32>::max() || out.size() < 8) return std::nullopt;
  const u32 len = static_cast<u32>(out.size());
  for (usize i = 0; i < 4; ++i) out[4 + i] = static_cast<u8>(len >> (8 * i));
  return out;
}

std::optional<ShapeBody> shape(u16 id, std::array<u8, 4> rgba, std::span<const Contour<Point>> contours) {
  for (const Contour<Point>& contour : contours) {
    if (!contour.closed()) return std::nullopt;
  }
  std::array<i32, 4> bounds{0, 0, 0, 0};
  bool any = false;
  for (const Contour<Point>& contour : contours) {
    for (const Point p : contour.points()) {
      if (!any) {
        bounds = {p.x, p.x, p.y, p.y};
        any = true;
        continue;
      }
      bounds[0] = std::min(bounds[0], p.x);
      bounds[1] = std::max(bounds[1], p.x);
      bounds[2] = std::min(bounds[2], p.y);
      bounds[3] = std::max(bounds[3], p.y);
    }
  }
  Bits bits;
  bits.bytes = {static_cast<u8>(id), static_cast<u8>(id >> 8)};
  const u32 bounds_bits = field_bits(bounds);
  if (bounds_bits > WIDEST_FIELD_BITS) return std::nullopt;
  bits.put(bounds_bits, 5);
  for (const i32 value : bounds) bits.put_signed(value, bounds_bits);
  // Byte-aligned from here: one solid fill style, no line styles, then one
  // fill-index bit and no line-index bits.
  bits.free = 0;
  bits.bytes.insert(bits.bytes.end(), {u8{1}, u8{0}});
  bits.bytes.insert(bits.bytes.end(), rgba.begin(), rgba.end());
  bits.bytes.insert(bits.bytes.end(), {u8{0}, u8{0x10}});
  bool first = true;
  for (const Contour<Point>& contour : contours) {
    bits.put(0, 1);
    bits.put(first ? (FILL_STYLE_0 | MOVE_TO) : MOVE_TO, 5);
    const std::array<i32, 2> origin{contour.start.x, contour.start.y};
    const u32 move_bits = field_bits(origin);
    bits.put(move_bits, 5);
    bits.put_signed(contour.start.x, move_bits);
    bits.put_signed(contour.start.y, move_bits);
    if (first) bits.put(1, 1);
    first = false;
    Point at = contour.start;
    for (const Edge<Point>& edge : contour.edges) {
      std::array<i32, 4> deltas{};
      usize count = 0;
      if (!edge.curve) {
        const std::optional<std::array<i32, 2>> line = delta(at, edge.to);
        if (!line) return std::nullopt;
        if ((*line)[0] == 0 && (*line)[1] == 0) continue;
        deltas = {(*line)[0], (*line)[1], 0, 0};
        count = 2;
      } else {
        const std::optional<std::array<i32, 2>> control = delta(at, edge.control);
        if (!control) return std::nullopt;
        const std::optional<std::array<i32, 2>> anchor = delta(edge.control, edge.to);
        if (!anchor) return std::nullopt;
        deltas = {(*control)[0], (*control)[1], (*anchor)[0], (*anchor)[1]};
        count = 4;
      }
      const std::span<const i32> used(deltas.data(), count);
      const u32 edge_bits = std::max<u32>(field_bits(used), 2);
      if (edge_bits > WIDEST_EDGE_BITS) return std::nullopt;
      // An edge record: straight or curved, the deltas' width less two, and
      // for a straight edge its general form (both deltas).
      bits.put(edge.curve ? 0b10u : 0b11u, 2);
      bits.put(edge_bits - 2, 4);
      if (!edge.curve) bits.put(1, 1);
      for (const i32 value : used) bits.put_signed(value, edge_bits);
      at = edge.to;
    }
  }
  // The end record: a non-edge record with no flags.
  bits.put(0, 6);
  return ShapeBody{.id = id, .bytes = std::move(bits.bytes)};
}

}  // namespace larp::gfx
