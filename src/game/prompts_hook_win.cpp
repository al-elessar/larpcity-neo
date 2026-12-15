// Hands the redrawn icon movie to the title (port of larp-game
// prompts/hook.rs, 06c7b857, with the slot checks of larp-loader windows.rs:
// code_address, read_pointer, write_pointer; every look served and the class
// lookup's hook of upstream larp #3135); see prompts.h.
#include "larp/game/prompts.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <format>
#include <limits>
#include <mutex>

#include "larp/core/log.h"
#include "larp/loader/detour.h"
#include "larp/pe/image.h"

namespace larp::game::prompts::hook {
namespace {

using detail::AssignString;
using detail::BuildAddress;
using detail::ClassLookup;
using detail::InMemory;
using detail::Location;
using detail::Request;
using detail::UiString;

/// The released build's log target for these lines.
constexpr std::string_view kModule = "larp_game::prompts::hook";

/// The most distinct icon movies redrawn in one run; the title has one.
constexpr usize MOST_DRAWN = 8;
/// The most places in the store remembered at once; the oldest go first.
constexpr usize MOST_STORED = 64;
/// A UI runtime string is a pointer to a block, with flags in these bits
/// (seen in the strings the title passes).
constexpr uptr STRING_FLAG_MASK = 3;
/// Where the text starts in a string's block, after a size and a count
/// (seen there too).
constexpr usize STRING_TEXT_OFFSET_BYTES = 12;

/// The title's own functions, set once before the pointer is replaced.
struct Title {
  BuildAddress* build_address = nullptr;
  AssignString* assign_string = nullptr;
  /// Tests only: the labels' outlines in place of the host's fonts.
  GlyphSource glyph;
};
std::atomic<const Title*> g_title{nullptr};

using Look = prompts::detail::Look;

/// The styles the icon movie is redrawn in when the store hands it over, and
/// what picks among them on each load; set once with the hook.
struct Choice {
  std::vector<Style> styles;
  Pick pick;
};
std::atomic<const Choice*> g_choice{nullptr};

/// Whether the class lookup's hook is placed: only then may the title's own
/// icon classes be live ones, which ask the probe (upstream larp #5365).
std::atomic<bool> g_live_linkage{false};

/// The styles drawn; key caps until the hook is placed.
std::span<const Style> drawn_styles() {
  static constexpr Style kKeyCaps[] = {Style::KeyCaps};
  const Choice* choice = g_choice.load(std::memory_order_acquire);
  return choice != nullptr ? std::span<const Style>(choice->styles) : std::span<const Style>(kKeyCaps);
}

/// What this load shows; key caps until the hook is placed.
Look picked_look() {
  const Choice* choice = g_choice.load(std::memory_order_acquire);
  return choice != nullptr && choice->pick ? choice->pick() : Look(Style::KeyCaps);
}

/// The choice last logged (look_index), so that each change is logged once.
std::atomic<u8> g_logged{0xFF};

/// Logs what the title loads the icon movie with, when it changed.
void log_choice(Look look) {
  const u8 code = static_cast<u8>(prompts::detail::look_index(look));
  if (g_logged.exchange(code, std::memory_order_relaxed) == code) return;
  const std::string_view what = !look                       ? "its Xbox pictures"
                                : *look == Style::KeyCaps   ? "key caps"
                                                            : "PlayStation symbols";
  log_text(Level::Info, kModule, std::format("prompts: the title loads the icon movie with {}", what));
}

/// Warnings logged once each, however often their cause comes back.
enum class Warning : u8 { Unreadable, NothingDrawn, TooManyMovies, NoAlternates };
std::atomic<u8> g_warned{0};

void warn_once(Warning warning) {
  const u8 bit = static_cast<u8>(1u << static_cast<u8>(warning));
  if ((g_warned.fetch_or(bit, std::memory_order_relaxed) & bit) != 0) return;
  const std::string_view name = warning == Warning::Unreadable     ? "Unreadable"
                                : warning == Warning::NothingDrawn ? "NothingDrawn"
                                : warning == Warning::TooManyMovies ? "TooManyMovies"
                                                                    : "NoAlternates";
  log_text(Level::Warn, kModule, std::format("prompts: the icon movie keeps its gamepad pictures warning={}", name));
}

/// A movie the store handed over and our copy of it redrawn in a style.
struct Drawn {
  std::vector<u8> original;
  Style style = Style::KeyCaps;
  std::span<const u8> redrawn;
};

/// Where the store keeps a movie we serve copies of: one per look its own
/// icon classes show (nullopt: the title's Xbox pictures), each exporting
/// every look under its alternate classes (with_alternates).
struct Stored {
  std::string tag;
  uptr address = 0;
  usize len = 0;
  std::vector<std::pair<Look, std::span<const u8>>> served;
};

/// A served copy of an icon movie, made once for each distinct original and
/// look of its own icon classes.
struct Combined {
  std::vector<u8> original;
  Look base;
  bool link_originals = false;
  std::span<const u8> movie;
};

/// The redrawn movies, one per distinct original and style; icon movies that
/// could not be redrawn in a style; the served copies; and where the store
/// keeps each original. A redrawn or served movie is never freed: the title
/// may read it for as long as it runs.
struct Kept {
  std::vector<Drawn> drawn;
  std::vector<std::pair<Style, std::vector<u8>>> refused;
  std::vector<Combined> combined;
  std::vector<Stored> stored;
};

/// Held only to look up or change an entry: never across a call into the
/// title, a redraw or a log line.
std::mutex g_kept_lock;
Kept g_kept;

/// Rust's str::from_utf8: whether `text` is well-formed UTF-8.
bool is_utf8(std::span<const u8> text) {
  usize i = 0;
  while (i < text.size()) {
    const u8 lead = text[i];
    if (lead < 0x80) {
      ++i;
      continue;
    }
    usize more = 0;
    u8 low = 0x80, high = 0xBF;  // the range of the first continuation byte
    if (lead >= 0xC2 && lead <= 0xDF) {
      more = 1;
    } else if (lead >= 0xE0 && lead <= 0xEF) {
      more = 2;
      if (lead == 0xE0) low = 0xA0;
      if (lead == 0xED) high = 0x9F;
    } else if (lead >= 0xF0 && lead <= 0xF4) {
      more = 3;
      if (lead == 0xF0) low = 0x90;
      if (lead == 0xF4) high = 0x8F;
    } else {
      return false;
    }
    if (text.size() - i <= more) return false;
    if (text[i + 1] < low || text[i + 1] > high) return false;
    for (usize k = 2; k <= more; ++k) {
      if (text[i + k] < 0x80 || text[i + k] > 0xBF) return false;
    }
    i += more + 1;
  }
  return true;
}

/// Rust's `usize::from_str_radix` and `str::parse::<usize>`: digits of
/// `radix` (10 or 16) after an optional `+`, no more than fit.
std::optional<usize> parse_usize(std::string_view text, u32 radix) {
  if (!text.empty() && text.front() == '+') text.remove_prefix(1);
  if (text.empty()) return std::nullopt;
  usize value = 0;
  for (const char c : text) {
    u32 digit = 0;
    if (c >= '0' && c <= '9') {
      digit = static_cast<u32>(c - '0');
    } else if (radix == 16 && c >= 'a' && c <= 'f') {
      digit = static_cast<u32>(c - 'a') + 10;
    } else if (radix == 16 && c >= 'A' && c <= 'F') {
      digit = static_cast<u32>(c - 'A') + 10;
    } else {
      return std::nullopt;
    }
    if (value > (std::numeric_limits<usize>::max() - digit) / radix) return std::nullopt;
    value = value * radix + digit;
  }
  return value;
}

/// A copy of the movie at `memory`; nullopt when its header does not name an
/// uncompressed movie of that length. `memory` names bytes the title holds
/// readable for this call.
std::optional<std::vector<u8>> copy_of(const InMemory& memory) {
  const u8* from = reinterpret_cast<const u8*>(memory.address);
  // The first bytes of the ones the title names; InMemory names at least a
  // header's worth.
  std::array<u8, gfx::HEADER_BYTES> header{};
  std::memcpy(header.data(), from, header.size());
  if (!gfx::names_movie(header, memory.len)) return std::nullopt;
  // Copied, since the store reuses its buffer.
  return std::vector<u8>(from, from + memory.len);
}

/// Bytes kept for as long as the process runs: the title may read them.
std::span<const u8> leak(std::vector<u8> bytes) {
  const std::vector<u8>* kept = new std::vector<u8>(std::move(bytes));  // never freed
  return *kept;
}

bool same(std::span<const u8> a, std::span<const u8> b) { return std::ranges::equal(a, b); }

/// It is not the icon movie.
struct NotIconMovie {};

/// The copy of `original` redrawn in `style`, drawn once for each distinct
/// original and style. nullopt when the icon movie cannot be drawn in it; an
/// icon movie that cannot be drawn in a style is remembered, and not tried
/// again. `fonts` holds the host's fonts once a character is asked for.
std::expected<std::optional<std::span<const u8>>, NotIconMovie> redrawn(std::span<const u8> original, Style style,
                                                                         const Title& title,
                                                                         std::optional<Fonts>& fonts) {
  const auto drawn_before = [&](const Kept& kept) -> std::optional<std::span<const u8>> {
    for (const Drawn& drawn : kept.drawn) {
      if (drawn.style == style && same(drawn.original, original)) return drawn.redrawn;
    }
    return std::nullopt;
  };
  const auto refused_before = [&](const Kept& kept) {
    return std::ranges::any_of(kept.refused,
                               [&](const auto& refused) { return refused.first == style && same(refused.second, original); });
  };
  {
    std::unique_lock lock(g_kept_lock);
    if (const auto before = drawn_before(g_kept)) return before;
    if (refused_before(g_kept)) return std::nullopt;
    if (g_kept.drawn.size() >= MOST_DRAWN) {
      lock.unlock();
      warn_once(Warning::TooManyMovies);
      return std::nullopt;
    }
  }
  const GlyphSource from_fonts = [&fonts](char32_t character) {
    if (!fonts) fonts.emplace();
    return fonts->glyph(character);
  };
  // Key caps are the one style this build draws (install drops the others).
  std::expected<std::vector<u8>, Refusal> result = key_caps(original, title.glyph ? title.glyph : from_fonts);
  if (result) {
    std::unique_lock lock(g_kept_lock);
    if (const auto before = drawn_before(g_kept)) return before;
    const std::span<const u8> movie = leak(std::move(*result));
    g_kept.drawn.push_back(
        Drawn{.original = std::vector<u8>(original.begin(), original.end()), .style = style, .redrawn = movie});
    lock.unlock();
    log_text(Level::Info, kModule, std::format("prompts: key caps drawn into the icon movie bytes={}", movie.size()));
    return movie;
  }
  if (result.error() == Refusal::NotIconMovie) return std::unexpected(NotIconMovie{});
  const Warning warning = result.error() == Refusal::Unreadable ? Warning::Unreadable : Warning::NothingDrawn;
  {
    const std::scoped_lock lock(g_kept_lock);
    if (g_kept.refused.size() < MOST_DRAWN && !refused_before(g_kept))
      g_kept.refused.emplace_back(style, std::vector<u8>(original.begin(), original.end()));
  }
  warn_once(warning);
  return std::nullopt;
}

/// Which icon numbers each look (look_index) is exported under in every
/// icon movie served, as bits; none until one is made.
std::array<std::atomic<u64>, 3> g_exported{};

void note_exported(std::span<const prompts::detail::Exported> exported) {
  for (const prompts::detail::Exported& look : exported)
    g_exported[prompts::detail::look_index(look.look)].fetch_or(look.numbers, std::memory_order_relaxed);
}

/// The title's own icon movie, kept for as long as it runs: once for each
/// distinct movie.
std::span<const u8> own_movie(std::span<const u8> original) {
  static std::mutex own_lock;
  static std::vector<std::span<const u8>> own;
  const std::scoped_lock lock(own_lock);
  for (const std::span<const u8> movie : own) {
    if (same(movie, original)) return movie;
  }
  const std::span<const u8> movie = leak(std::vector<u8>(original.begin(), original.end()));
  if (own.size() < MOST_DRAWN) own.push_back(movie);
  return movie;
}

/// The copy of `original` served when its own icon classes show `base`:
/// that look (`base_movie`) with every look of `looks` exported under its
/// alternate classes; made once for each distinct original and base.
/// `base_movie` itself when that cannot be made, or the cache is full.
std::span<const u8> combined(std::span<const u8> original, Look base, std::span<const u8> base_movie,
                             std::span<const std::pair<Look, std::span<const u8>>> looks) {
  const bool link_originals = g_live_linkage.load(std::memory_order_acquire);
  // Linkage and export users must share the live class as well. Their
  // pictures stay the title's own (Xbox), so that what runs no AS3, or a
  // copy that cannot be made, keeps no key-cap snapshot.
  if (link_originals) {
    base = std::nullopt;
    base_movie = own_movie(original);
  }
  const auto made_before = [&](const Kept& kept) -> std::optional<std::span<const u8>> {
    for (const Combined& made : kept.combined) {
      if (made.base == base && made.link_originals == link_originals && same(made.original, original))
        return made.movie;
    }
    return std::nullopt;
  };
  {
    const std::scoped_lock lock(g_kept_lock);
    if (const auto movie = made_before(g_kept)) return *movie;
    if (g_kept.combined.size() >= MOST_DRAWN * 3) return base_movie;
  }
  auto made = prompts::detail::with_alternates(base_movie, looks, link_originals);
  if (!made) {
    warn_once(Warning::NoAlternates);
    return base_movie;
  }
  std::unique_lock lock(g_kept_lock);
  if (const auto movie = made_before(g_kept)) return *movie;
  const std::span<const u8> movie = leak(std::move(made->first));
  g_kept.combined.push_back(Combined{.original = std::vector<u8>(original.begin(), original.end()),
                                    .base = base,
                                    .link_originals = link_originals,
                                    .movie = movie});
  lock.unlock();
  note_exported(made->second);
  log_text(Level::Info, kModule,
           std::format("prompts: the icon movie carries every look, for the prompts to follow the last device used "
                       "bytes={}",
                       movie.size()));
  return movie;
}

/// Keeps the copies served of the movie at `memory` when it is the icon
/// movie (one per look of drawn_styles() that could be drawn, and the
/// title's own), and forgets what the store kept under its tag before.
/// `memory` names bytes the title holds readable for this call.
void keep(const InMemory& memory, const Title& title) {
  std::vector<std::pair<Look, std::span<const u8>>> copies;
  if (const std::optional<std::vector<u8>> original = copy_of(memory)) {
    std::optional<Fonts> fonts;
    std::vector<std::pair<Style, std::span<const u8>>> drawn;
    for (const Style style : drawn_styles()) {
      const auto copy = redrawn(*original, style, title, fonts);
      // No other style makes it the icon movie.
      if (!copy) break;
      if (*copy) drawn.emplace_back(style, **copy);
    }
    if (!drawn.empty()) {
      std::vector<std::pair<Look, std::span<const u8>>> looks = {{std::nullopt, own_movie(*original)}};
      for (const auto& [style, movie] : drawn) looks.emplace_back(style, movie);
      for (const auto& [look, movie] : looks) copies.emplace_back(look, combined(*original, look, movie, looks));
    }
  }
  const std::scoped_lock lock(g_kept_lock);
  std::erase_if(g_kept.stored, [&](const Stored& stored) { return stored.tag == memory.tag; });
  if (copies.empty()) return;
  if (g_kept.stored.size() >= MOST_STORED) g_kept.stored.erase(g_kept.stored.begin());
  g_kept.stored.push_back(Stored{
      .tag = std::string(memory.tag), .address = memory.address, .len = memory.len, .served = std::move(copies)});
}

/// The copies served of the movie the store keeps at `memory`, one per look
/// of its own icon classes.
std::optional<std::vector<std::pair<Look, std::span<const u8>>>> served(const InMemory& memory) {
  const std::scoped_lock lock(g_kept_lock);
  for (const Stored& stored : g_kept.stored) {
    if (stored.tag == memory.tag && stored.address == memory.address && stored.len == memory.len)
      return stored.served;
  }
  return std::nullopt;
}

/// Answers a movie that loads the icon movie by name with our copy whose own
/// icon classes show the look picked now (the title's Xbox pictures when the
/// look picked was not drawn).
void serve(const Title& title, UiString* out, UiString name, const InMemory& memory) {
  const auto copies = served(memory);
  if (!copies) return;
  const Look picked = picked_look();
  auto chosen = std::ranges::find_if(*copies, [&](const auto& copy) { return copy.first == picked; });
  if (chosen == copies->end())
    chosen = std::ranges::find_if(*copies, [](const auto& copy) { return !copy.first.has_value(); });
  if (chosen == copies->end()) return;
  // The name in the caller's record, owned by the caller.
  const std::optional<std::string> asked = detail::read_text(name);
  if (!asked) return;
  const std::string text = detail::address_text(chosen->second, *asked);
  // The title's own string assignment on the answer string, the way the
  // title's function has just assigned it; the text is copied.
  title.assign_string(out, text.c_str());
  log_choice(chosen->first);
}

/// The live class name of each icon number, made once.
const std::array<std::string, 64>& live_names() {
  static const std::array<std::string, 64> names = [] {
    std::array<std::string, 64> made;
    for (u32 number = 0; number < made.size(); ++number)
      made[number] = prompts::detail::icon_class(prompts::detail::LIVE_PLATFORM, number);
    return made;
  }();
  return names;
}

/// `ApplicationDomain.getDefinition` as it was.
std::atomic<uptr> g_class_lookup{0};

/// A detour error as larp-loader's `Display` prints it (the wording of
/// apps/larp/loader_text.h, which this library does not reach).
std::string detour_error_text(const detour::Error& e) {
  switch (e.code) {
    case detour::Errc::Length:
      return std::format("a detour displaces 5 to {} bytes and a patch as many as it replaces, not {}",
                         detour::kMaxDisplaced, e.at);
    case detour::Errc::Displacement: return std::format("a displacement at {} is not inside the displaced bytes", e.at);
    case detour::Errc::OtherCode: return std::format("the code at {:#x} is not the code the hook was written for", e.at);
    case detour::Errc::NoRoom: return std::format("no free page near {:#x}", e.at);
    case detour::Errc::Reach: return std::format("{:#x} is out of reach of a 32-bit displacement", e.at);
    case detour::Errc::Protect: return std::format("the code at {:#x} cannot be made writable", e.at);
  }
  return "a detour error";
}

// ---- the image's addresses (larp-loader windows.rs) ----

/// Whether `len` bytes at `rva` lie in a code section; nullopt when they lie
/// in no one section.
std::optional<bool> in_code(const pe::ImageInfo& info, u32 rva, u32 len) {
  constexpr u32 SCN_MEM_EXECUTE = 0x2000'0000;
  if (rva > std::numeric_limits<u32>::max() - len) return std::nullopt;
  const u32 end = rva + len;
  for (const pe::Section& section : info.sections) {
    if (section.rva > std::numeric_limits<u32>::max() - section.virtual_size) continue;
    if (rva >= section.rva && end <= section.rva + section.virtual_size)
      return (section.characteristics & SCN_MEM_EXECUTE) != 0;
  }
  return std::nullopt;
}

/// The pointer slot at `rva`, or why it is none.
std::expected<uptr*, std::string> pointer_slot(uptr base, const pe::ImageInfo& info, u32 rva) {
  if (rva > std::numeric_limits<u32>::max() - 8 || rva + 8 > info.size_of_image)
    return std::unexpected(std::format("{:#x} is outside the image", rva));
  if (rva % 8 != 0) return std::unexpected(std::format("the pointer slot at {:#x} is not 8-byte aligned", rva));
  if (in_code(info, rva, 8) != std::optional<bool>(false))
    return std::unexpected(std::format("the pointer slot at {:#x} is not in a data section", rva));
  return reinterpret_cast<uptr*>(base + rva);
}

/// The address of the code at `rva`, in a code section.
std::expected<uptr, std::string> code_address(uptr base, const pe::ImageInfo& info, u32 rva) {
  if (rva >= info.size_of_image) return std::unexpected(std::format("{:#x} is outside the image", rva));
  if (in_code(info, rva, 1) != std::optional<bool>(true))
    return std::unexpected(std::format("{:#x} is not in a code section", rva));
  return base + rva;
}

std::expected<void, std::string> write_slot(uptr* slot, u32 rva, uptr value) {
  DWORD old = 0;
  if (VirtualProtect(slot, 8, PAGE_READWRITE, &old) == 0) {
    return std::unexpected(std::format("the page of the slot at {:#x} could not be made writable: os error {}", rva,
                                       GetLastError()));
  }
  *static_cast<volatile uptr*>(slot) = value;
  DWORD ignored = 0;
  VirtualProtect(slot, 8, old, &ignored);
  return {};
}

}  // namespace

std::expected<void, std::string> install(uptr base, const pe::ImageInfo& info, HookOffsets offsets,
                                         std::vector<Style> styles, Pick pick) {
  const std::expected<uptr, std::string> assign_string = code_address(base, info, offsets.string_assign.value);
  if (!assign_string) return std::unexpected(assign_string.error());
  const u32 slot_rva = offsets.movie_address_builder.value;
  const std::expected<uptr*, std::string> slot = pointer_slot(base, info, slot_rva);
  if (!slot) return std::unexpected(slot.error());
  // No title thread runs, per the caller.
  const uptr build_address = *static_cast<volatile uptr*>(*slot);
  constexpr std::string_view kNotATitlePointer = "the pointer does not lead to code of the image";
  if (build_address < base || build_address - base > std::numeric_limits<u32>::max())
    return std::unexpected(std::string(kNotATitlePointer));
  if (!code_address(base, info, static_cast<u32>(build_address - base)))
    return std::unexpected(std::string(kNotATitlePointer));
  // Both addresses are code of the build the offsets belong to, checked to
  // lie in its code sections, and the types are those functions' arguments.
  if (!detail::set_title(reinterpret_cast<BuildAddress*>(build_address),
                         reinterpret_cast<AssignString*>(*assign_string)))
    return std::unexpected(std::string("the hook is already placed"));
  // Not ported: PlayStation symbols (prompts.h). Where that style is picked,
  // the title's own pictures show.
  std::erase(styles, Style::PlayStation);
  if (!detail::set_choice(std::move(styles), std::move(pick)))
    return std::unexpected(std::string("the hook is already placed"));
  if (const auto written = write_slot(*slot, slot_rva, reinterpret_cast<uptr>(&detail::movie_address)); !written)
    return written;
  // Without the lookup hook, prompts follow the last device used only from
  // the icon movie's next load.
  std::string error;
  if (const std::expected<uptr, std::string> at = code_address(base, info, offsets.class_lookup.value); !at) {
    error = at.error();
  } else {
    // The start of the lookup in the build the offsets belong to, whose
    // first bytes are checked against the entry, which holds whole
    // instructions with no relative operand; no title thread runs, per the
    // caller.
    const detour::Res<> placed = detour::detour(*at, offsets.class_lookup_entry, {},
                                                reinterpret_cast<uptr>(&detail::class_lookup), g_class_lookup);
    if (!placed) error = detour_error_text(placed.error());
  }
  if (!error.empty()) {
    log_text(Level::Warn, kModule,
             std::format("prompts: icons on screen change look only when the icon movie loads again error=\"{}\"",
                         error));
  } else {
    g_live_linkage.store(true, std::memory_order_release);
  }
  return {};
}

namespace detail {

std::optional<Request> request_of(u32 kind) noexcept {
  switch (kind) {
    case 0: return Request::HandedOver;
    case 3: return Request::LoadedByAMovie;
    default: return std::nullopt;
  }
}

std::optional<InMemory> InMemory::parse(std::string_view text) {
  constexpr std::string_view kPrefix = "memory:$";
  if (!text.starts_with(kPrefix)) return std::nullopt;
  text.remove_prefix(kPrefix.size());
  const usize colon = text.find(':');
  if (colon == std::string_view::npos) return std::nullopt;
  std::string_view fields = text.substr(0, colon);
  const std::string_view tag = text.substr(colon + 1);
  // The fields, split at commas: the address, the length, and more that are
  // not read.
  const usize first_comma = fields.find(',');
  const std::optional<usize> address = parse_usize(fields.substr(0, first_comma), 16);
  if (!address || first_comma == std::string_view::npos) return std::nullopt;
  fields.remove_prefix(first_comma + 1);
  const std::optional<usize> len = parse_usize(fields.substr(0, fields.find(',')), 10);
  if (!len) return std::nullopt;
  if (*address == 0 || *len < gfx::HEADER_BYTES || *len > LARGEST_MOVIE_BYTES) return std::nullopt;
  // The span is read as `address..address + len`, so one that wraps names
  // bytes past the end of the address space (upstream larp #4275).
  if (*address > std::numeric_limits<usize>::max() - *len) return std::nullopt;
  return InMemory{.address = *address, .len = *len, .tag = tag};
}

std::string address_text(std::span<const u8> movie, std::string_view name) {
  // With the store's own tag in the text instead, the title's screen stayed
  // black (measured with the Rust build).
  return std::format("memory:${:016X},{},0:darner:{}", reinterpret_cast<uptr>(movie.data()), movie.size(), name);
}

std::optional<std::string> read_text(UiString string) {
  const uptr block = string.value & ~STRING_FLAG_MASK;
  if (block == 0) return std::nullopt;
  if (block > std::numeric_limits<uptr>::max() - STRING_TEXT_OFFSET_BYTES) return std::nullopt;
  const u8* from = reinterpret_cast<const u8*>(block + STRING_TEXT_OFFSET_BYTES);
  std::array<u8, TEXT_BUFFER_BYTES> bytes{};
  for (usize at = 0; at < TEXT_BUFFER_BYTES; ++at) {
    // The text ends in a NUL, and the read stops at it.
    const u8 byte = from[at];
    if (byte == 0) {
      if (at == 0 || !is_utf8(std::span<const u8>(bytes.data(), at))) return std::nullopt;
      return std::string(reinterpret_cast<const char*>(bytes.data()), at);
    }
    bytes[at] = byte;
  }
  return std::nullopt;
}

void movie_address(void* self, UiString* out, const Location* location) {
  const Title* title = g_title.load(std::memory_order_acquire);
  if (title == nullptr) return;
  // The title's own function with the title's own arguments.
  title->build_address(self, out, location);
  if (out == nullptr || location == nullptr) return;
  // The caller's record and its answer string, which the caller owns for
  // this call.
  Location asked;
  UiString answer;
  std::memcpy(&asked, location, sizeof asked);
  std::memcpy(&answer, out, sizeof answer);
  const std::optional<Request> request = request_of(asked.kind);
  if (!request) return;
  // The answer the title has just assigned, owned by the caller.
  const std::optional<std::string> text = read_text(answer);
  if (!text) return;
  const std::optional<InMemory> memory = InMemory::parse(*text);
  if (!memory) return;
  switch (*request) {
    // The store has just read the movie into the bytes it names.
    case Request::HandedOver: keep(*memory, *title); break;
    case Request::LoadedByAMovie: serve(*title, out, asked.name, *memory); break;
  }
}

bool set_title(BuildAddress* build_address, AssignString* assign_string, GlyphSource glyph) {
  const Title* mine = new Title{build_address, assign_string, std::move(glyph)};
  const Title* none = nullptr;
  if (g_title.compare_exchange_strong(none, mine, std::memory_order_acq_rel)) return true;
  delete mine;
  return false;
}

bool set_choice(std::vector<Style> styles, Pick pick) {
  const Choice* mine = new Choice{std::move(styles), std::move(pick)};
  const Choice* none = nullptr;
  if (g_choice.compare_exchange_strong(none, mine, std::memory_order_acq_rel)) return true;
  delete mine;
  return false;
}

bool holds_object(const u32* out) noexcept {
  if (out == nullptr || (out[0] & VALUE_KIND_MASK) != VALUE_OBJECT) return false;
  uptr object = 0;
  std::memcpy(&object, out + VALUE_OBJECT_OFFSET_WORDS, sizeof object);
  return object != 0;
}

std::optional<std::string_view> redirected(std::span<const u8> name) {
  namespace pd = prompts::detail;
  const std::string_view text(reinterpret_cast<const char*>(name.data()), name.size());
  if (text == pd::LOOK_PROBE) return pd::LOOK_MARKERS[pd::look_index(picked_look())];
  if (!text.starts_with(pd::ICON_CLASS)) return std::nullopt;
  const std::optional<u32> number = pd::icon_number(name);
  if (!number || *number >= 64) return std::nullopt;
  u64 all = 0;
  for (const std::atomic<u64>& look : g_exported) all |= look.load(std::memory_order_relaxed);
  if ((all & (u64{1} << *number)) == 0) return std::nullopt;
  return live_names()[*number];
}

u64 exported(usize look_index) noexcept {
  return look_index < g_exported.size() ? g_exported[look_index].load(std::memory_order_relaxed) : 0;
}

ClassLookup* use_class_lookup(ClassLookup* original) noexcept {
  return reinterpret_cast<ClassLookup*>(
      g_class_lookup.exchange(reinterpret_cast<uptr>(original), std::memory_order_acq_rel));
}

bool use_live_linkage(bool on) noexcept { return g_live_linkage.exchange(on, std::memory_order_acq_rel); }

void class_lookup(uptr vm, uptr domain, u32* out, const u8* name, u32 len) {
  // The function as it was, same signature.
  auto* const original = reinterpret_cast<ClassLookup*>(g_class_lookup.load(std::memory_order_acquire));
  if (out != nullptr && name != nullptr && len > 0 && len <= 256) {
    // The caller's string data, `len` bytes long, alive for the call.
    if (const std::optional<std::string_view> alternate = redirected(std::span<const u8>(name, len))) {
      // The title's arguments, with a name of ours that lives as long as
      // the process.
      original(vm, domain, out, reinterpret_cast<const u8*>(alternate->data()), static_cast<u32>(alternate->size()));
      // The lookup has just written its answer value there.
      if (holds_object(out)) return;
    }
  }
  // The title's own call.
  original(vm, domain, out, name, len);
}

}  // namespace detail

}  // namespace larp::game::prompts::hook
