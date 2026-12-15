// The stand-in pad held back while the pad in use is gone (port of larp-hle's
// gameinput/drop_pause.rs, upstream larp #6582); see drop_pause.h.
#include "larp/hle/modules/gameinput/drop_pause.h"

#include <string_view>

#include "larp/core/log.h"

namespace larp::hle::gameinput {
namespace {

std::string_view last_text(std::optional<LastInput> last) {
  if (!last) return "none";
  switch (*last) {
    case LastInput::KeyboardMouse: return "keyboard_mouse";
    case LastInput::Pad: return "pad";
    case LastInput::PlayStationPad: return "playstation_pad";
  }
  return "none";
}

}  // namespace

bool DropPause::poll(const Seen& seen) {
  const bool lost = had_pad_ && !seen.any_pad;
  const bool found = !had_pad_ && seen.any_pad;
  had_pad_ = seen.any_pad;
  if (held_) {
    if (found) {
      LARP_LOG(Info, "gameinput", "input: a pad connected after the pad in use dropped out");
      held_ = false;
    } else if (seen.last == LastInput::KeyboardMouse) {
      LARP_LOG(Info, "gameinput",
               "input: keyboard or mouse used after the pad dropped out: the keyboard's stand-in pad connects");
      held_ = false;
    }
  } else if (lost) {
    if (seen.blocked) {
      LARP_LOG(Info, "gameinput",
               "input: the pad in use is gone while F10 or the pipeline hold owns input: the stand-in pad connects");
    } else if (!seen.last || *seen.last == LastInput::KeyboardMouse) {
      LARP_LOG(Info, "gameinput", "input: a pad is gone, but it was not the device used last: the stand-in pad connects",
               log_arg("last", last_text(seen.last)));
    } else {
      LARP_LOG(Info, "gameinput",
               "input: the pad in use is gone: the title is left with no gamepad (its own controller-disconnected "
               "screen) until the keyboard, mouse or a pad");
      held_ = true;
    }
  }
  return held_;
}

}  // namespace larp::hle::gameinput
