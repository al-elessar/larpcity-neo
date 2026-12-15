// Let the title see the pad in use drop out (port of larp-hle's
// gameinput/drop_pause.rs, upstream larp #6582). The keyboard's stand-in pad
// connects whenever the host has no pad, so when the last one went the title
// was handed another gamepad in the same poll: it never showed its own
// "controller disconnected" screen (which pauses play, and which it did show
// later, when the stand-in it had taken to went as the pad came back). Now,
// when the pad in use goes, the stand-in is held back: the title has no
// gamepad and shows that screen. The next use of the keyboard or mouse
// brings the stand-in (the keyboard and mouse carry on, the title's screen
// asks for its A); a pad connecting again is the title's to take.
//
// "In use" is the device the player used last, as the button prompts follow
// it (gameinput.h's last_input()): a pad left idle, say switched off on its
// own while the keyboard plays, changes nothing. Not while F10 or the
// pipeline hold owns input.
#pragma once

#include <optional>

#include "larp/hle/modules/gameinput.h"

namespace larp::hle::gameinput {

/// The host's input at one poll.
struct Seen {
  /// A host pad is connected.
  bool any_pad = false;
  /// The device the player used last, this poll's input included.
  std::optional<LastInput> last;
  /// F10 or the pipeline hold owns input.
  bool blocked = false;
};

class DropPause {
 public:
  /// One poll: whether the keyboard's stand-in pad is held back.
  bool poll(const Seen& seen);

 private:
  bool had_pad_ = false;
  bool held_ = false;
};

}  // namespace larp::hle::gameinput
