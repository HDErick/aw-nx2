// aw-nx (2026-11-29): RumbleShaper (sdk/include/rex/input/rumble_shaper.h) against what a title sends, a millisecond
// at a time, as the Switch driver's rumble thread drives it. The cases are mw3-android's RumbleMotorTest's (a shot's
// falling curve, sustained fire, a title that stops calling) and this port's: two motors, amplitudes in proportion.
//   clang++ -O2 -std=c++20 -Isdk/include sdk/tests/rumble_shaper_test.cpp -o out/tests/rumble_shaper_test.exe
#include <cmath>
#include <cstdio>
#include <vector>

#include "rex/input/rumble_shaper.h"

using rex::input::RumbleShaper;

namespace {

int g_failed = 0;

#define CHECK(cond, ...)                 \
  do {                                   \
    if (!(cond)) {                       \
      ++g_failed;                        \
      std::printf("FAILED %s: ", #cond); \
      std::printf(__VA_ARGS__);          \
      std::printf("\n");                 \
    }                                    \
  } while (0)

struct Sent {
  int64_t at;
  RumbleShaper::Speeds speeds;
};

struct Asked {
  int64_t at;
  uint16_t left, right;
};

// The title's calls played against the shaper to `until` ms; every send, and what the pad holds each millisecond.
struct Run {
  std::vector<Sent> sent;
  std::vector<RumbleShaper::Speeds> held;
};

Run Play(RumbleShaper& shaper, const std::vector<Asked>& asked, int64_t until) {
  Run run;
  size_t next = 0;
  RumbleShaper::Speeds pad;
  for (int64_t now = 0; now <= until; ++now) {
    bool called = false;
    while (next < asked.size() && asked[next].at <= now) {
      shaper.Set(now, asked[next].left, asked[next].right);
      ++next;
      called = true;
    }
    // The rumble thread wakes at a call and at NextAt(): Poll() anywhere else must have nothing to say.
    RumbleShaper::Speeds send;
    const bool woken = called || shaper.NextAt() <= now;
    if (shaper.Poll(now, &send)) {
      CHECK(woken, "a send at %lld ms the thread would have slept through", (long long)now);
      run.sent.push_back({now, send});
      pad = send;
    }
    run.held.push_back(pad);
  }
  return run;
}

// A shot: full speed, then a little less every 60 Hz frame for 30 frames, then rest.
std::vector<Asked> Shot(int64_t at, uint16_t peak_left, uint16_t peak_right) {
  std::vector<Asked> asked;
  for (int frame = 0; frame < 30; ++frame) {
    const double f = 1.0 - frame / 30.0;
    asked.push_back({at + int64_t(frame * 1000 / 60), uint16_t(peak_left * f), uint16_t(peak_right * f)});
  }
  asked.push_back({at + 500, 0, 0});
  return asked;
}

void TestProportion() {
  CHECK(RumbleShaper::AmplitudeOf(0) == 0.0f, "rest");
  CHECK(RumbleShaper::AmplitudeOf(65535) == 1.0f, "full");
  CHECK(std::fabs(RumbleShaper::AmplitudeOf(32768) - 0.5f) < 0.001f, "half is %f", RumbleShaper::AmplitudeOf(32768));
  CHECK(std::fabs(RumbleShaper::AmplitudeOf(6553) - 0.1f) < 0.001f, "a tenth is %f", RumbleShaper::AmplitudeOf(6553));
  // The player's vibration strength: in proportion to what the title asks, 0 is rest, 100 is the title's own speed.
  for (int percent : {0, 15, 30, 60, 100})
    for (uint32_t s : {0u, 1u, 100u, 6553u, 32767u, 65535u}) {
      const uint16_t got = RumbleShaper::AtStrength(uint16_t(s), percent);
      CHECK(std::abs(int(got) - int(s * uint32_t(percent) / 100)) <= 1, "%u at %d %% is %u", s, percent, got);
      CHECK((got == 0) == (s == 0 || percent == 0), "%u at %d %%: rest only for rest or off (%u)", s, percent, got);
    }
  CHECK(RumbleShaper::AtStrength(65535, 45) == 29491, "full at 45 %% is %u", RumbleShaper::AtStrength(65535, 45));
  CHECK(RumbleShaper::AtStrength(65535, 100) == 65535 && RumbleShaper::AtStrength(65535, 400) == 65535, "clamped");
  CHECK(RumbleShaper::AtStrength(65535, -5) == 0, "below 0");
  for (uint32_t s = 1; s <= 65535; ++s)
    if (RumbleShaper::AtStrength(uint16_t(s), 45) < RumbleShaper::AtStrength(uint16_t(s - 1), 45)) {
      CHECK(false, "strength not monotonic at %u", s);
      break;
    }
  // The bands: the high (audible) one a quarter of the light motor at most, the low one the heavy motor and half the
  // light one, at most 1; rest is rest; both follow the speeds.
  for (uint32_t l : {0u, 1000u, 19660u, 65535u})
    for (uint32_t r : {0u, 1000u, 9830u, 32767u, 65535u}) {
      const RumbleShaper::Bands b = RumbleShaper::BandsOf({uint16_t(l), uint16_t(r)});
      CHECK(b.high <= 0.25f * RumbleShaper::AmplitudeOf(uint16_t(r)) + 1e-6f, "high band %f for light %u", b.high, r);
      CHECK(b.low >= RumbleShaper::AmplitudeOf(uint16_t(l)) && b.low <= 1.0f, "low band %f for heavy %u", b.low, l);
      CHECK((b.low == 0 && b.high == 0) == (l == 0 && r == 0), "rest only at rest (%u, %u)", l, r);
    }
  CHECK(std::fabs(RumbleShaper::BandsOf({19660, 9830}).low - 0.375f) < 0.001f, "the default's full shake, low band");
  CHECK(std::fabs(RumbleShaper::BandsOf({19660, 9830}).high - 0.0375f) < 0.001f, "the default's full shake, high band");
  CHECK(RumbleShaper::BandsOf({0, 20000}).low > RumbleShaper::BandsOf({0, 10000}).low, "the light motor is felt");
  for (uint32_t s = 1; s <= 65535; ++s)
    if (RumbleShaper::AmplitudeOf(uint16_t(s)) < RumbleShaper::AmplitudeOf(uint16_t(s - 1))) {
      CHECK(false, "not monotonic at %u", s);
      break;
    }
}

void TestShot() {
  RumbleShaper shaper;
  const Run run = Play(shaper, Shot(100, 60000, 30000), 1000);
  CHECK(!run.sent.empty() && run.sent.front().at == 100, "the rise is not sent at once");
  CHECK(run.sent.front().speeds.left == 60000 && run.sent.front().speeds.right == 30000, "the peak");
  // The fall: at most a send every step, each lower than the one before (the decreases are applied), then rest.
  CHECK(run.sent.size() >= 5 && run.sent.size() <= 500 / RumbleShaper::kStepMs + 2, "%zu sends for a 30-frame shot",
        run.sent.size());
  for (size_t i = 1; i < run.sent.size(); ++i) {
    CHECK(run.sent[i].speeds.left < run.sent[i - 1].speeds.left, "send %zu does not fall", i);
    if (!run.sent[i].speeds.AtRest())
      CHECK(run.sent[i].at - run.sent[i - 1].at >= RumbleShaper::kStepMs, "sends %lld and %lld ms",
            (long long)run.sent[i - 1].at, (long long)run.sent[i].at);
  }
  CHECK(run.sent.back().speeds.AtRest() && run.sent.back().at == 600, "rest at %lld ms", (long long)run.sent.back().at);
  // What the pad holds is never above what the title last asked for by more than one step's fall, and never below it.
  CHECK(run.held[99].AtRest() && run.held[1000].AtRest(), "at rest outside the shot");
  // A second shot during the fall rises at once.
  RumbleShaper again;
  auto two = Shot(100, 60000, 0);
  two.push_back({330, 65535, 0});
  two.push_back({700, 0, 0});
  std::sort(two.begin(), two.end(), [](const Asked& a, const Asked& b) { return a.at < b.at; });
  const Run run2 = Play(again, two, 400);
  bool rose = false;
  for (const Sent& s : run2.sent) rose |= s.at == 330 && s.speeds.left == 65535;
  CHECK(rose, "the second shot's rise was delayed");
}

void TestOneMotorRises() {
  // The light motor rises while the heavy one falls: sent at once, both values.
  RumbleShaper shaper;
  const Run run = Play(shaper, {{0, 40000, 0}, {10, 30000, 20000}, {20, 0, 0}}, 100);
  CHECK(run.sent.size() == 3, "%zu sends", run.sent.size());
  CHECK(run.sent.size() == 3 && run.sent[1].at == 10 && run.sent[1].speeds.left == 30000 &&
            run.sent[1].speeds.right == 20000,
        "the mixed change");
}

void TestHeld() {
  // Sustained fire: the title sets full speed once and holds it for 1.9 s. Held throughout and sent again in between.
  RumbleShaper shaper;
  const Run run = Play(shaper, {{0, 65535, 20000}, {1900, 0, 0}}, 2500);
  for (int64_t now = 0; now < 1900; ++now)
    if (run.held[now].left != 65535 || run.held[now].right != 20000) {
      CHECK(false, "not held at %lld ms", (long long)now);
      break;
    }
  CHECK(run.held[1900].AtRest(), "the release is not at once");
  CHECK(run.sent.size() == 1 + 1899 / RumbleShaper::kRenewMs + 1, "%zu sends", run.sent.size());
  // The title sets the same speed every frame: no more sends than that.
  RumbleShaper every_frame;
  std::vector<Asked> asked;
  for (int64_t t = 0; t < 1900; t += 16) asked.push_back({t, 65535, 20000});
  asked.push_back({1900, 0, 0});
  const Run run2 = Play(every_frame, asked, 2500);
  CHECK(run2.sent.size() == run.sent.size(), "%zu sends with a call a frame", run2.sent.size());
}

void TestCutOff() {
  // A title that stops calling with the motors on: let go after the hold, and not started again.
  RumbleShaper shaper;
  const int64_t until = RumbleShaper::kHoldMs + 3000;
  const Run run = Play(shaper, {{500, 0x8000, 0x4000}}, until);
  for (int64_t now = 500; now < 500 + RumbleShaper::kHoldMs; ++now)
    if (run.held[now].left != 0x8000) {
      CHECK(false, "let go early at %lld ms", (long long)now);
      break;
    }
  for (int64_t now = 500 + RumbleShaper::kHoldMs; now <= until; ++now)
    if (!run.held[now].AtRest()) {
      CHECK(false, "still on at %lld ms", (long long)now);
      break;
    }
  CHECK(shaper.NextAt() == RumbleShaper::kNotYet, "the thread would wake again");
  // The same speed asked again changes nothing; another speed starts it again.
  RumbleShaper::Speeds send;
  shaper.Set(until + 1, 0x8000, 0x4000);
  CHECK(!shaper.Poll(until + 1, &send), "the cut-off speed came back");
  shaper.Set(until + 2, 0x9000, 0x4000);
  CHECK(shaper.Poll(until + 2, &send) && send.left == 0x9000, "a new speed after the cut-off");
  // A title that keeps changing its speed is never cut off.
  RumbleShaper busy;
  std::vector<Asked> asked;
  for (int64_t t = 0; t < 15000; t += 100) asked.push_back({t, uint16_t(30000 + (t / 100 % 2) * 1000), 0});
  const Run run2 = Play(busy, asked, 15000);
  for (int64_t now = 0; now <= 15000; ++now)
    if (run2.held[now].AtRest()) {
      CHECK(false, "a changing speed cut off at %lld ms", (long long)now);
      break;
    }
}

void TestPause() {
  RumbleShaper shaper;
  RumbleShaper::Speeds send;
  shaper.Set(0, 50000, 50000);
  CHECK(shaper.Poll(0, &send), "the rise");
  shaper.Reset();
  CHECK(shaper.playing().AtRest() && shaper.target().AtRest(), "not at rest after the pause");
  CHECK(!shaper.Poll(1, &send) && !shaper.Poll(5000, &send), "a send after the pause");
  CHECK(shaper.NextAt() == RumbleShaper::kNotYet, "the thread would wake after the pause");
  // Back in the game: the title's next speed starts at once.
  shaper.Set(6000, 20000, 0);
  CHECK(shaper.Poll(6000, &send) && send.left == 20000, "the first speed after the pause");
}

void TestRest() {
  RumbleShaper shaper;
  const Run run = Play(shaper, {{0, 0, 0}, {100, 0, 0}}, 500);
  CHECK(run.sent.empty(), "%zu sends at rest", run.sent.size());
}

}  // namespace

int main() {
  TestProportion();
  TestShot();
  TestOneMotorRises();
  TestHeld();
  TestCutOff();
  TestPause();
  TestRest();
  std::printf("rumble_shaper_test: %d failed\n", g_failed);
  return g_failed ? 1 : 0;
}
