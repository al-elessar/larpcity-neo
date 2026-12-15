// Which button pictures the title's prompts get, and the key-cap hook's
// placing (port of the released Rust build's run.rs, 06c7b857:
// `prompts_asked`, `auto_prompt_style`, `pick_prompt_style` and the block of
// `run` that places the hook; `follow_last_input` of upstream larp #3135).
//
//   LARP_PROMPTS=auto (default):
//     LARP_CONTROLS=auto: follow the last device used, prompts already on
//       screen included (key caps after a key or the mouse; the title's own
//       pictures after a pad). Until anything is used, as below.
//     otherwise, chosen once at start:
//       LARP_CONTROLS=mnk                      -> keyboard key caps
//       a DualSense/DS4 pad is connected       -> PlayStation symbols
//       LARP_CONTROLS=pad, or an XInput pad    -> the title's own pictures
//       no controller at all                   -> keyboard key caps
//   LARP_PROMPTS=playstation|ps|dualsense: PlayStation symbols
//   LARP_PROMPTS=keys|keycaps|keyboard|kb: keyboard key caps
//   LARP_PROMPTS=xbox: the title's own pictures
//
// This build draws no PlayStation symbols (larp/game/prompts.h): where that
// style is chosen, the title's own pictures stay and the line says so.
#pragma once

#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include "larp/core/base.h"
#include "larp/game/prompts.h"
#include "larp/hle/modules/gameinput.h"
#include "larp/hle/modules/gameinput/controls.h"
#include "larp/loader/image.h"

namespace larp::app::prompts {

using game::prompts::Style;
using ControlsMode = hle::gameinput::controls::Mode;

/// What `LARP_PROMPTS` asks for.
struct Asked {
  enum class Kind : u8 {
    /// `auto`, and unset, empty or unknown: chosen at start.
    Auto,
    /// `xbox`: the title's own prompts.
    Xbox,
    /// `playstation` (`ps`, `dualsense`) or `keys` (`keycaps`, `keyboard`,
    /// `kb`).
    Forced,
  };
  Kind kind = Kind::Auto;
  /// Of Forced.
  Style style = Style::KeyCaps;
  friend constexpr bool operator==(const Asked&, const Asked&) = default;
};

/// `LARP_PROMPTS` (nullopt: unset), as larp::switches::word_in reads it.
[[nodiscard]] Asked prompts_asked(std::optional<std::string_view> value);

/// The choice of `LARP_PROMPTS=auto`: key caps when mouse and keyboard is
/// asked for (`LARP_CONTROLS=mnk`) or no controller is connected,
/// PlayStation symbols for a DualSense or DualShock 4, else the title's own
/// pictures (nullopt). The pad checks are asked only when needed (an empty
/// XInput slot is slow to answer).
[[nodiscard]] std::optional<Style> pick_prompt_style(ControlsMode mode, const std::function<bool()>& playstation_pad,
                                                     const std::function<bool()>& xinput_pad);

/// What `LARP_PROMPTS=auto` shows under `LARP_CONTROLS=auto` for the last
/// device used: key caps for the keyboard and mouse, PlayStation symbols for
/// a native DualSense/DS4, and for another pad (XInput or SDL, which do not
/// say what it is) PlayStation symbols when a PlayStation pad was there at
/// start, else the title's own pictures (nullopt). `at_start` until anything
/// is used. (This build draws no PlayStation symbols: where they are picked,
/// the title's own pictures show.)
[[nodiscard]] std::optional<Style> follow_last_input(std::optional<hle::gameinput::LastInput> last,
                                                     std::optional<Style> at_start);

/// Whether a HID device path names a PlayStation pad by its vendor and
/// product id (`vid_054c&pid_0ce6` on USB, `vid&0002054c_pid&0ce6` on
/// Bluetooth): both DualShock 4 revisions and their wireless adapter, the
/// DualSense and the DualSense Edge.
[[nodiscard]] bool playstation_pad_in_path(std::string_view path);

/// Places the key-cap hook in the title's image when `LARP_PROMPTS` and the
/// pads ask for key caps and the build (by the hash of its executable) is
/// one whose offsets are known. Returns the line for `larp run`'s output
/// (`prompts        Keyboard key caps: hook placed`, or why not), nullopt
/// where there is nothing to say. The image is mapped and bound, and no
/// title thread runs yet.
[[nodiscard]] std::optional<std::string> place(const loader::LoadedImage& image, std::string_view blake3_hex);

}  // namespace larp::app::prompts
