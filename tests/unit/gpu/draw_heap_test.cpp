// draw.rs's pass over the view heap's buffer views (gpu/draw_heap.h,
// gpu-draw-7b): view_shifts' cache and its buffer kept at its first use, a
// sampler heap passed over; heap_buffers' pass once per list and once per
// frame, every slot at a heap's first pass and the named ones after, the
// copies refreshed in the order of their numbers over the span their views
// cover, an unwatched copy at most once a frame; a slot the title left alone
// whose memory a buffer the GPU owns now meets is not mirrored again (upstream
// #5071). Through the templates with a stand-in of what they ask. The refdiff
// mode gpu-draw-heap runs them against the Rust's lines.
#include <algorithm>
#include <array>
#include <random>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "check.h"
#include "larp/gpu/draw_heap.h"
#include "larp/gpu/shadow_copy.h"

using namespace larp;
namespace dr = larp::gpu::draw;
namespace sh = larp::gpu::shadow;

#define CK(...) CHECK((__VA_ARGS__))

namespace {

struct Host {
  int n = 0;
};
struct St {
  std::array<usize, 2> heaps{};
  std::array<std::tuple<u64, std::array<usize, 2>, u64>, 2> heap_tables{};
};

struct Fake {
  u64 id = 1;
  std::set<usize> used;
  std::vector<usize> kept;
  bool sampler_one = false;
  u64 frame_now = 1;
  std::vector<u32> written;
  u32 count = 4;
  std::array<sh::ShadowRef, 2> copies{sh::Shadow::make(std::make_shared<u64>(1), nullptr, 0, 0x1000, 0x1000),
                                      sh::Shadow::make(std::make_shared<u64>(2), nullptr, 0, 0x2000, 0x1000)};
  std::vector<std::tuple<int, u64, u64>> refreshed;
  Host host_heap{7};
  int passes_logged = 0;
  // What the next pass is told changed; the buffers the GPU owns; whether a
  // registered buffer holds a watch; the slots mirrored.
  std::vector<std::pair<u64, u64>> changes;
  std::vector<std::pair<u64, u64>> taken;
  bool registered = false;
  std::vector<u32> mirrored;

  u64 list_id() const { return id; }
  bool first_use(usize key) { return used.insert(key).second; }
  void keep(usize buffer) { kept.push_back(buffer); }
  static bool fast() { return true; }
  u64 frame() const { return frame_now; }
  static usize heap(usize h) { return h; }
  bool samplers(usize h) const { return sampler_one && h == 1; }
  const Host* host(usize) const { return &host_heap; }
  static std::optional<u64> shifts_gpu(const Host&) { return 0xa000; }
  static std::optional<usize> shifts_buffer(const Host&) { return 0x50; }
  static std::optional<u64> strides_gpu(const Host&) { return 0xb000; }
  static std::optional<usize> strides_buffer(const Host&) { return 0x60; }
  static usize host_key(const Host& h) { return reinterpret_cast<usize>(&h); }
  static u64 seq() { return 0; }
  static u64 ended_count() { return 0; }
  std::optional<std::vector<std::pair<u64, u64>>> changes_in(u64, u64) { return std::exchange(changes, {}); }
  static std::optional<std::vector<u32>> ended_in(u64, u64) { return std::vector<u32>{}; }
  std::vector<u32> buffer_changes(const Host&) { return std::exchange(written, {}); }
  std::vector<u32> buffer_slots(const Host&) const {
    std::vector<u32> out;
    for (u32 i = 0; i < count; ++i) out.push_back(i);
    return out;
  }
  static std::optional<u64> handle(usize, u32 index) { return 0x100 + u64{index}; }
  std::optional<u32> mirror(const Host&, u32 index, u64) {
    mirrored.push_back(index);
    return index;
  }
  static std::optional<std::string> device_removed() { return std::nullopt; }
  static std::optional<u32> view(u64 h) { return static_cast<u32>(h); }
  static std::string view_debug(u32 v) { return std::to_string(v); }
  static void removed(const std::string&, u32, const std::string&) {}
  static void log_removal_context() {}
  // Slot i reads copy i % 2 at [start + 16 i, + 16).
  std::optional<dr::HeapWatched> buffer_copy_watched(u32 i) const {
    dr::HeapWatched w;
    const u64 start = (i % 2 == 0 ? 0x1000 : 0x2000) + 16 * u64{i};
    w.watch = {start, start + 16};
    w.copy = std::tuple<dr::ShadowRef, u64, u64>{copies[i % 2], start, 16};
    return w;
  }
  static std::optional<u32> entry_at(u64) { return std::nullopt; }
  bool touches_taken(u64 at, u64 len) const {
    return std::ranges::any_of(taken, [&](const auto& t) { return t.first < at + len && at < t.second; });
  }
  bool keep_mirror(u64, u64) const { return registered; }
  static bool live_table_placed(u64) { return false; }
  bool unwatched(const dr::ShadowRef& s) const { return s == copies[1]; }
  int number(const dr::ShadowRef& s) const { return s == copies[0] ? 1 : 2; }
  u64 copy_id(const dr::ShadowRef& s) const { return static_cast<u64>(number(s)); }
  void refresh(const dr::ShadowRef& s, u64 from, u64 len) { refreshed.emplace_back(number(s), from, len); }
  void debug_log(usize, u32, usize, u64, u64) { ++passes_logged; }
};

}  // namespace

TEST(draw_heap_view_shifts) {
  Fake f;
  St st;
  st.heaps = {1, 2};
  CK(dr::view_shifts_by(f, st) == 0xa000u);
  CK(f.kept.size() == 1u && f.kept[0] == 0x50u);
  CK(std::get<0>(st.heap_tables[1]) == 1u && std::get<2>(st.heap_tables[1]) == 0xa000u);
  // The cache: nothing asked again, nothing kept again.
  CK(dr::view_shifts_by(f, st) == 0xa000u);
  CK(f.kept.size() == 1u);
  // Another list: the table asked again; the buffer is kept once per list
  // (this stand-in's lists share their first uses, so not again).
  f.id = 2;
  CK(dr::view_shifts_by(f, st) == 0xa000u);
  CK(std::get<0>(st.heap_tables[1]) == 2u && f.kept.size() == 1u);
  // A sampler heap first: the other one is the view heap; none bound: none.
  f.sampler_one = true;
  st.heaps = {1, 0};
  CK(!dr::view_shifts_by(f, st).has_value());
}

TEST(draw_heap_heap_buffers) {
  Fake f;
  St st;
  st.heaps = {1, 0};
  dr::HeapPass pass;
  {
    const std::lock_guard lock(dr::heap_picks_lock());
    dr::heap_picks().erase(Fake::host_key(f.host_heap));
  }
  // The heap's first pass: every slot; copy 1 (slots 0, 2) over 0x1000..0x1030,
  // copy 2 (slots 1, 3) over 0x2010..0x2040, in the order of their numbers.
  CK(dr::heap_buffers_by(f, st, pass) == 0xb000u);
  CK(f.kept.size() == 1u && f.kept[0] == 0x60u);
  CK(f.refreshed.size() == 2u);
  CK(f.refreshed[0] == std::tuple<int, u64, u64>{1, 0x1000, 0x30});
  CK(f.refreshed[1] == std::tuple<int, u64, u64>{2, 0x2010, 0x30});
  CK(pass.logged.load() == 4u && f.passes_logged == 1);
  // Another list in the same frame: its strides kept, no pass.
  f.id = 2;
  f.used.clear();
  CK(dr::heap_buffers_by(f, st, pass) == 0xb000u);
  CK(f.kept.size() == 2u && f.refreshed.size() == 2u);
  // The next frame, a third list: slot 3 was written and is looked at;
  // both copies refreshed again (copy 2's whole refresh was last frame's).
  f.id = 3;
  f.used.clear();
  f.frame_now = 2;
  f.written = {3};
  CK(dr::heap_buffers_by(f, st, pass) == 0xb000u);
  CK(f.refreshed.size() == 4u);
  // The same frame for a fourth list after the FRAME mark is set back (as a
  // pass would see the frame again): copy 2 is unwatched, not refreshed twice
  // in one frame; copy 1 is.
  f.id = 4;
  f.used.clear();
  pass.frame.store(1);
  CK(dr::heap_buffers_by(f, st, pass) == 0xb000u);
  CK(f.refreshed.size() == 5u && std::get<0>(f.refreshed[4]) == 1);
  {
    const std::lock_guard lock(dr::heap_picks_lock());
    const dr::Picks& p = dr::heap_picks().at(Fake::host_key(f.host_heap));
    CK(p.passes == 3u && p.views == 4u && p.slots.size() == 4u && p.spans.size() == 2u);
    dr::heap_picks().erase(Fake::host_key(f.host_heap));
  }
}

// Upstream #5071's decision: only an unwritten slot with a watch that meets a
// taken buffer and that no registered buffer holds; what is not needed is not
// asked.
TEST(draw_heap_stale_taken_slot_decision) {
  const std::pair<u64, u64> watch{0x1000, 0x2000};
  CK(dr::should_skip_stale_taken_slot(false, watch, [] { return true; }, [] { return false; }));
  CK(!dr::should_skip_stale_taken_slot(false, watch, [] { return true; }, [] { return true; }));
  bool asked_taken = false, asked_registered = false;
  const auto taken = [&] {
    asked_taken = true;
    return true;
  };
  const auto registered = [&] {
    asked_registered = true;
    return false;
  };
  CK(!dr::should_skip_stale_taken_slot(true, watch, taken, registered) && !asked_taken && !asked_registered);
  CK(!dr::should_skip_stale_taken_slot(false, {0x2000, 0x2000}, taken, registered) && !asked_taken);
  CK(!dr::should_skip_stale_taken_slot(false, watch, [] { return false; }, registered) && !asked_registered);
}

// A deferred slot keeps its watch, so a change or release names it again, and
// no copy; a slot with a table entry is deferred only while the entry names a
// live placed buffer.
TEST(draw_heap_defer_taken_keeps_the_watch_without_a_copy) {
  const auto copy = sh::Shadow::make(std::make_shared<u64>(1), nullptr, 0, 0x3000, 0x1000);
  const std::pair<u64, u64> watch{0x3000, 0x4000};
  const auto meets_watch = [&](u64 from, u64 to) { return std::pair{from, to} == watch; };
  const auto none = [](u64, u64) { return false; };
  const auto never = [] {
    CHECK(false);
    return false;
  };
  dr::Picks picks;
  picks.put(7, dr::Picked{dr::PickedCopy{copy, watch.first, watch.second}, watch, {}});
  CK(picks.views == 1u && picks.spans.size() == 1u);
  for (int i = 0; i < 2; ++i) {
    CK(picks.defer_taken(7, false, meets_watch, none, never));
    CK(picks.views == 0u && picks.spans.empty() && picks.slots.at(7).watch == watch && !picks.slots.at(7).copy);
    std::vector<u32> named;
    picks.changed_slots(std::vector<std::pair<u64, u64>>{{0x3800, 0x3801}}, named);
    CK(named == std::vector<u32>{7});
  }
  CK(!picks.defer_taken(7, true, meets_watch, none, never));
  CK(!picks.defer_taken(7, false, meets_watch, [](u64, u64) { return true; }, never));
  CK(!picks.defer_taken(8, false, meets_watch, none, never));
  dr::Picks table;
  table.put(7, dr::Picked{{}, watch, 4u});
  CK(table.by_entry.contains({4u, 7u}));
  CK(table.defer_taken(7, false, meets_watch, none, [] { return true; }));
  CK(!table.defer_taken(7, false, meets_watch, none, [] { return false; }));
  (void)table.take(7);
  CK(table.by_entry.empty() && table.by_watch.empty());
}

// Through the pass: slot 0's memory becomes a buffer the GPU owns. Named by a
// change and not written, it is not mirrored and its copy's span no longer
// covers it; written again, or held by a registered buffer, it is mirrored as
// any.
TEST(draw_heap_pass_leaves_an_untouched_slot_over_a_taken_buffer) {
  Fake f;
  St st;
  st.heaps = {1, 0};
  dr::HeapPass pass;
  const auto erase = [&] {
    const std::lock_guard lock(dr::heap_picks_lock());
    dr::heap_picks().erase(Fake::host_key(f.host_heap));
  };
  const auto pass_at = [&](u64 frame) {
    f.id = frame;
    f.used.clear();
    f.frame_now = frame;
    f.mirrored.clear();
    f.refreshed.clear();
    CK(dr::heap_buffers_by(f, st, pass) == 0xb000u);
  };
  erase();
  pass_at(1);
  CK(f.mirrored == std::vector<u32>{0, 1, 2, 3});
  CK(f.refreshed.size() == 2u && f.refreshed[0] == std::tuple<int, u64, u64>{1, 0x1000, 0x30});
  // A buffer taken over slot 0's watch [0x1000, 0x1010), told as a change.
  f.taken = {{0x1000, 0x1010}};
  f.changes = {{0x1000, 0x1010}};
  pass_at(2);
  CK(f.mirrored.empty());
  CK(f.refreshed.size() == 2u && f.refreshed[0] == std::tuple<int, u64, u64>{1, 0x1020, 0x10});
  {
    const std::lock_guard lock(dr::heap_picks_lock());
    const dr::Picks& p = dr::heap_picks().at(Fake::host_key(f.host_heap));
    CK(p.views == 3u && p.slots.size() == 4u && !p.slots.at(0).copy);
    CK(p.slots.at(0).watch == std::pair<u64, u64>{0x1000, 0x1010});
  }
  // The title writes slot 0 again: mirrored, its copy back in the span.
  f.written = {0};
  pass_at(3);
  CK(f.mirrored == std::vector<u32>{0});
  CK(f.refreshed.size() == 2u && f.refreshed[0] == std::tuple<int, u64, u64>{1, 0x1000, 0x30});
  // Not written but held by a registered buffer: mirrored as any.
  f.changes = {{0x1000, 0x1010}};
  f.registered = true;
  pass_at(4);
  CK(f.mirrored == std::vector<u32>{0});
  erase();
}

TEST(draw_heap_changed_slots_match_full_scan) {
  using Range = std::pair<u64, u64>;
  dr::Picks picks;
  std::map<u32, Range> expected;
  constexpr u64 page = dr::Picks::kPage;
  const auto put = [&](u32 slot, Range range) {
    (void)picks.take(slot);
    picks.put(slot, dr::Picked{{}, range, {}});
    expected[slot] = range;
  };
  const auto verify = [&](std::vector<Range> changes) {
    dr::joined(changes);
    std::vector<u32> want{9999}, got{9999};
    for (const auto& [slot, watch] : expected)
      if (dr::meets(changes, watch)) want.push_back(slot);
    picks.changed_slots(changes, got);
    std::ranges::sort(want);
    std::ranges::sort(got);
    CK(want == got);
  };
  put(1, {page - 1, 6 * page});
  put(2, {page, page + 1});
  put(3, {page, page + 1});
  put(4, {~u64{0} - 1, ~u64{0}});
  put(5, {0, 1});
  verify({});
  verify({{0, page}, {6 * page, 7 * page}});
  verify({{5 * page, 5 * page + 1}});
  verify({{~u64{0} - 1, ~u64{0}}});
  put(2, {page - 1, 6 * page});
  verify({{page, page + 1}});
  std::mt19937_64 rng(8675309);
  const auto interval = [&]() -> Range {
    const u64 start = rng() % (96 * page);
    return {start, start + rng() % (3 * page)};
  };
  for (u32 i = 0; i < 4096; ++i) {
    const u32 slot = static_cast<u32>(rng() % 512);
    if (i % 5 == 0) {
      (void)picks.take(slot);
      expected.erase(slot);
    } else {
      put(slot, i % 3 == 0 ? Range{12, 25} : interval());
    }
    if (i % 8 == 0) verify({interval(), interval(), {17, 18}, interval()});
  }
  verify({{0, ~u64{0}}});
  for (const auto& item : expected) (void)picks.take(item.first);
  CK(picks.pages.empty() && picks.by_watch.empty() && picks.slots.empty());
}
