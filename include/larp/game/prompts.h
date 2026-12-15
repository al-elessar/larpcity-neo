// Keyboard key caps in place of the title's gamepad button pictures (port of
// larp-game prompts.rs, prompts/font.rs and prompts/hook.rs of the released
// Rust build, 06c7b857).
//
// The title draws a control's prompt as an icon of one UI movie, picked by
// an icon number, and has icons for gamepad controls only. key_caps redraws
// that movie: each icon becomes the key that the keyboard's stand-in gamepad
// (or the mouse and keyboard bindings, use_bound_keys) binds to the icon's
// control. hook::install hands the redrawn movie to the title. The movie is
// recognised by its structure, and nothing of it is kept here. Prompts do
// not follow rebinding. They follow a device change (upstream larp #3135):
// the movie served carries every look under classes of its own
// (detail::with_alternates), and the hook answers the title's class lookups
// with the look picked now (hook::Pick). The title's animated prompts keep
// their own pictures.
//
// Not ported: the released build's other style, a PlayStation pad's symbols
// (prompts/playstation.rs). `Style::PlayStation` is named so that the
// LARP_PROMPTS words read the same; nothing draws it, and the runner leaves
// the title's own pictures where the Rust would draw that style.
#pragma once

#include <array>
#include <cstddef>
#include <expected>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "larp/core/base.h"
#include "larp/core/pad.h"
#include "larp/formats/gfx.h"
#include "larp/game/prompt_offsets.h"

namespace larp::pe {
struct ImageInfo;
}

namespace larp::game::prompts {

using pad::PadControl;

/// What the icon movie's button pictures become.
enum class Style : u8 {
  /// Key caps of the keys the keyboard's stand-in gamepad binds.
  KeyCaps,
  /// A PlayStation pad's symbols. Not drawn by this build (see above).
  PlayStation,
};

/// A position in ems, x right; y up from the baseline in a glyph, down from
/// the first row's baseline once placed in a label.
using EmPoint = std::array<double, 2>;

/// A character's outline, outer contours clockwise, and how far the pen
/// moves after it.
struct Glyph {
  std::vector<gfx::Contour<EmPoint>> contours;
  double advance_ems = 0.0;
  friend bool operator==(const Glyph&, const Glyph&) = default;
};

/// The outline of a character, or nullopt for one without a glyph.
using GlyphSource = std::function<std::optional<Glyph>(char32_t)>;

/// Why a movie was not redrawn.
enum class Refusal : u8 {
  /// It is not the icon movie.
  NotIconMovie,
  /// It is the icon movie, but it places something this module cannot read.
  Unreadable,
  /// It is the icon movie, but no icon of it could be drawn: a glyph is
  /// missing, or a shape is drawn elsewhere too.
  NothingDrawn,
};

/// Each control's keys, first choice first.
using BoundKeys = std::vector<std::pair<PadControl, std::vector<u8>>>;

/// What a key cap shows for a virtual key (UTF-8); nullopt for a key without
/// one. Mouse buttons (virtual keys 1, 2, 4, 5 and 6) and the modifiers are
/// there for the mouse and keyboard bindings (use_bound_keys); the stand-in
/// pad binds none of them.
[[nodiscard]] std::optional<std::string_view> key_label(u8 virtual_key);

/// Has the prompts name letters as `printed` gives them: the letter the
/// player's keyboard prints where the US layout has each of A to Z. Called
/// before the hook is placed; false when given already. (Nothing in the
/// released build calls it; it is here as there.)
bool use_printed_letters(const std::array<u8, 26>& printed);

/// Has the prompts show `keys` instead of the stand-in pad's. Called before
/// the hook is placed; false when keys were given already. A control that
/// none of its keys can name (bound to the mouse wheel, or not at all: the
/// right stick is the mouse) keeps its gamepad picture.
bool use_bound_keys(BoundKeys keys);

/// `movie` with each known icon drawn as a key cap, labelled with `glyph`'s
/// outlines.
[[nodiscard]] std::expected<std::vector<u8>, Refusal> key_caps(std::span<const u8> movie, const GlyphSource& glyph);

/// The parts the tests and the comparison with the Rust reach.
namespace detail {

/// An icon number and the gamepad controls it pictures: the numbers in the
/// class names of the icon movie's sprites, matched to the pictures the
/// title's own icons show.
struct Icon {
  u32 number;
  std::span<const PadControl> controls;
};
[[nodiscard]] std::span<const Icon> icons() noexcept;

/// The controls an icon number pictures; empty for a number that is none.
[[nodiscard]] std::optional<std::span<const PadControl>> controls(u32 number) noexcept;

/// With bound keys, a control shows the first of its keys that has a label;
/// without (nullptr), the stand-in pad's key. nullopt when a control has no
/// label.
[[nodiscard]] std::optional<std::vector<std::string_view>> labels_for(const BoundKeys* bound,
                                                                      std::span<const PadControl> controls);

/// The key cap: a rounded square, clockwise.
[[nodiscard]] gfx::Contour<gfx::Point> cap();

/// The labels of `keys` placed in the cell, from `glyphs`: in one row, or in
/// two rows of two keys for four. nullopt when a character has no glyph.
[[nodiscard]] std::optional<std::vector<gfx::Contour<gfx::Point>>> label(
    std::span<const std::string_view> keys, const std::unordered_map<char32_t, Glyph>& glyphs);

/// The icon number a class name ends in, after its last `_`.
[[nodiscard]] std::optional<u32> icon_number(std::span<const u8> name);

/// key_caps with the bound keys given (nullptr: the stand-in pad's).
[[nodiscard]] std::expected<std::vector<u8>, Refusal> key_caps_with(std::span<const u8> movie,
                                                                    const GlyphSource& glyph,
                                                                    const BoundKeys* bound);

/// The contours of a native glyph outline (GDI's `GGO_NATIVE`): polygon
/// records (a size, a type and a start point) of curve records (a kind, a
/// count and that many points), every point a pair of 16.16 fixed-point
/// pixels at `EM_PIXELS` an em.
[[nodiscard]] std::optional<std::vector<gfx::Contour<EmPoint>>> outline_contours(std::span<const u8> bytes);

/// The size outlines are taken at.
inline constexpr i32 EM_PIXELS = 1024;

// ---- every look in one movie (upstream larp #3135) ----

/// A look of the icons: a style drawn, or nullopt for the title's own Xbox
/// pictures.
using Look = std::optional<Style>;

/// The start of the class name of each icon of the title's icon movie; the
/// icon number follows it.
inline constexpr std::string_view ICON_CLASS = "platform_xbsx.input_icons.Main_Button_";

/// The package prefix the icon classes of a look are copied under, in place
/// of `platform_xbsx`.
[[nodiscard]] std::string_view alternate_platform(Look look) noexcept;

/// The looks in the order of LOOK_MARKERS.
inline constexpr std::array<Look, 3> LOOKS = {std::nullopt, Style::KeyCaps, Style::PlayStation};

/// The index of `look` in LOOKS.
[[nodiscard]] usize look_index(Look look) noexcept;

/// The package prefix of the live icon classes, which show every look and
/// keep showing the one picked now.
inline constexpr std::string_view LIVE_PLATFORM = "platform_live";

/// The class a live icon looks up each frame; the lookup hook answers it
/// with the marker of the look picked now (LOOK_MARKERS).
inline constexpr std::string_view LOOK_PROBE = "larp_look.Current";

/// One empty class per look of LOOKS, for the probe to answer with.
inline constexpr std::array<std::string_view, 3> LOOK_MARKERS = {"larp_look.L0", "larp_look.L1", "larp_look.L2"};

/// The class name of icon `number` under `platform`.
[[nodiscard]] std::string icon_class(std::string_view platform, u32 number);

/// The icon numbers of one look that a movie made by with_alternates
/// exports, as bits.
struct Exported {
  Look look;
  u64 numbers = 0;
  friend bool operator==(const Exported&, const Exported&) = default;
};

/// `base` (an icon movie, as the title's or redrawn) with a copy of each
/// icon of every movie of `looks` (the title's icon movie and its redrawn
/// copies) exported again under that look's alternate_platform, and a live
/// class for each icon (LIVE_PLATFORM) that shows the look picked now, frame
/// by frame. An icon is copied when it is one still frame of shapes of its
/// own; which were is returned, per look. With `link_originals`, the
/// title's own icon classes of `base` are live classes too, so that a
/// movie that caches an icon's class follows the look as well (upstream
/// larp #5365); their pictures stay `base`'s for what runs no AS3.
[[nodiscard]] std::expected<std::pair<std::vector<u8>, std::vector<Exported>>, Refusal> with_alternates(
    std::span<const u8> base, std::span<const std::pair<Look, std::span<const u8>>> looks, bool link_originals);

}  // namespace detail

/// Glyph outlines from the host's fonts, for the key caps' labels: Segoe UI
/// in bold for letters and arrows, Segoe UI Symbol for the signs of Enter
/// and Backspace, each with the stand-ins Wine has. It reads outlines through
/// GDI and draws nothing. Windows only.
class Fonts {
 public:
  Fonts();
  ~Fonts();
  Fonts(const Fonts&) = delete;
  Fonts& operator=(const Fonts&) = delete;

  /// The character's outline from the first face that has it.
  [[nodiscard]] std::optional<Glyph> glyph(char32_t character) const;

 private:
  struct Font {
    void* dc = nullptr;
    void* font = nullptr;
  };
  std::array<Font, 2> fonts_{};
};

/// Hands the redrawn icon movie to the title.
///
/// The UI runtime asks one title function, through a pointer, for the
/// address of every movie it loads. install puts movie_address in that
/// pointer. The streaming store hands a movie over as an address in memory;
/// when that movie is the icon movie, a redrawn copy is kept. A movie that
/// later loads the icon movie by name is answered with the copy's address;
/// one that asks while the copy is still being drawn gets the original.
/// Nothing else about a request changes.
///
/// The copy carries every look, each under its own class names. A second
/// hook (detail::class_lookup) answers the title's lookup of an icon class
/// with a live icon that holds all the looks and shows the one Pick gives
/// now, so prompts already on screen follow the last device used (upstream
/// larp #3135).
namespace hook {

/// Picks what one load of the icon movie shows: nullopt for the title's own
/// Xbox pictures.
using Pick = std::function<std::optional<Style>()>;

/// Replaces the title's movie address pointer with the hook, which answers
/// each load of the icon movie with it redrawn in the style `pick` gives
/// then, one of `styles`; the title's own movie when `pick` gives none or a
/// style not in `styles`. (This build draws key caps only: PlayStation in
/// `styles` is dropped.) The pointer is read and checked, and the title's
/// functions kept, before it is written. The error is why the hook was not
/// placed, as the Rust words it. The class lookup is detoured too; when
/// that cannot be done, a warning says so and icons on screen change look
/// only when the icon movie loads again.
///
/// `base` and `info` are the mapped and bound image of the build `offsets`
/// belong to, and no title thread runs yet.
[[nodiscard]] std::expected<void, std::string> install(uptr base, const pe::ImageInfo& info, HookOffsets offsets,
                                                      std::vector<Style> styles, Pick pick);

namespace detail {

/// A UI runtime string: a pointer to a block, with flags in its low bits.
struct UiString {
  uptr value = 0;
};

/// The start of what the UI runtime passes to describe the movie it wants:
/// the kind of request and the movie's name. The parent's path follows, and
/// is not read.
struct Location {
  u32 kind = 0;
  UiString name;
};
static_assert(offsetof(Location, kind) == 0 && offsetof(Location, name) == 8);

/// The requests the hook acts on, by the kind the record names.
enum class Request : u8 {
  /// Kind 0: the streaming store has just read the movie into memory.
  HandedOver,
  /// Kind 3: a movie loads another movie by name.
  LoadedByAMovie,
};
[[nodiscard]] std::optional<Request> request_of(u32 kind) noexcept;

using BuildAddress = void(void*, UiString*, const Location*);
using AssignString = void(UiString*, const char*);

/// The size of the buffer a string's text is read into: text of 511 bytes
/// and its NUL at most.
inline constexpr usize TEXT_BUFFER_BYTES = 512;
/// The largest movie copied: the icon movie is 28 KB, and a larger one costs
/// a copy and a parse on the loading thread for nothing.
inline constexpr usize LARGEST_MOVIE_BYTES = usize{256} << 10;

/// A movie in memory, as the title's address text names it:
/// `memory:$<address, hex>,<length>,<number>:<tag>`.
struct InMemory {
  uptr address = 0;
  usize len = 0;
  std::string_view tag;
  friend bool operator==(const InMemory&, const InMemory&) = default;

  /// nullopt when the text names no movie, or one shorter than a movie's
  /// header or larger than this module copies, or one whose span starts
  /// near the top of the address space and would wrap past its end.
  [[nodiscard]] static std::optional<InMemory> parse(std::string_view text);
};

/// The address text for one of our movies, tagged with the name the movie
/// was asked for by.
[[nodiscard]] std::string address_text(std::span<const u8> movie, std::string_view name);

/// The text of `string`, read into a buffer of our own. nullopt when it is
/// empty, does not fit the buffer with its NUL, or is not UTF-8. `string` is
/// a live UI runtime string that no other thread changes.
[[nodiscard]] std::optional<std::string> read_text(UiString string);

/// The hook itself: the title's movie address function, with the icon
/// movie's address replaced by our copy's.
void movie_address(void* self, UiString* out, const Location* location);

/// For tests: the title's two functions, as install keeps them; false when
/// they were set already. `glyph`, when given, draws the labels in place of
/// the host's fonts.
bool set_title(BuildAddress* build_address, AssignString* assign_string, GlyphSource glyph = {});

/// For tests: the styles drawn and what picks among them, as install keeps
/// them; false when they were set already. Until set, key caps are drawn
/// and picked.
bool set_choice(std::vector<Style> styles, Pick pick);

/// The UI runtime's `ApplicationDomain.getDefinition`: the VM, the domain,
/// the value the answer is written to, and the name's bytes and length.
using ClassLookup = void(uptr vm, uptr domain, u32* out, const u8* name, u32 len);

/// A UI runtime value, as the lookup answers: its kind in the low 5 bits of
/// the first word, an object's pointer at word 4.
inline constexpr u32 VALUE_KIND_MASK = 0x1F;
inline constexpr u32 VALUE_OBJECT = 0xC;
inline constexpr usize VALUE_OBJECT_OFFSET_WORDS = 4;

/// Whether the lookup's answer at `out` is a class it found: an object with
/// a pointer. Anything else (a null object, another kind of value) counts as
/// not found. `out` is null or points at a value of at least
/// `VALUE_OBJECT_OFFSET_WORDS + 2` words.
[[nodiscard]] bool holds_object(const u32* out) noexcept;

/// The class to look up in place of `name`: an icon class of the title's
/// becomes that icon's live class, which shows every look, when every icon
/// movie served exports it; the live icons' probe becomes the marker of the
/// look picked now. nullopt for every other name.
[[nodiscard]] std::optional<std::string_view> redirected(std::span<const u8> name);

/// Which icon numbers the look of `look_index` (prompts::detail::LOOKS) is
/// exported under in the icon movies served, as bits; none until one is
/// made.
[[nodiscard]] u64 exported(usize look_index) noexcept;

/// For tests: the lookup the hook calls for the function as it was; returns
/// the one before.
ClassLookup* use_class_lookup(ClassLookup* original) noexcept;

/// For tests: whether the title's own icon classes are made live ones, as
/// once the class lookup's hook is placed (upstream larp #5365); returns the
/// setting before.
bool use_live_linkage(bool on) noexcept;

/// The second hook: in place of the UI runtime's
/// `ApplicationDomain.getDefinition(name)`, an icon class of the title's is
/// looked up as the look picked now (redirected); the title's own name when
/// that lookup does not answer with a class (holds_object), as for a movie
/// we did not serve.
void class_lookup(uptr vm, uptr domain, u32* out, const u8* name, u32 len);

}  // namespace detail
}  // namespace hook

}  // namespace larp::game::prompts
