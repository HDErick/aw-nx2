// aw-nx (2026-11-29): the title's two motor speeds shaped for a pad whose rumble is sent by request (the Switch's HD
// rumble, an IPC request a value), with the timing of mw3-android's rumble fix (RumbleMotor.kt, 526937c):
//
//  - a speed that rises is sent at once (a shot), and so is a fall to rest;
//  - a speed that only falls is sent at most every kStepMs (a shot's curve falls a little every frame: one request a
//    frame for each of them is what the fix took out), and the last value of the fall is always sent;
//  - a held speed is sent again every kRenewMs, so a pad that lost a request or was attached meanwhile gets it;
//  - a speed the title has not changed for kHoldMs is let go (a title that stopped calling: hung, or loading);
//  - Reset() is the pause: at rest at once (the caller sends the stop).
//
// The amplitude is the speed in proportion: 0 at rest, 65535 the band's full amplitude times the gain.
//
// Pure arithmetic over the times the caller gives (milliseconds, any origin): Set() each speed the title asks for,
// Poll() says what to send now, NextAt() when Poll() next has something to say without a new Set().
#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>

namespace rex::input {

class RumbleShaper {
 public:
  static constexpr int64_t kStepMs = 50;      // the shortest time between two sends of a speed that only falls
  static constexpr int64_t kRenewMs = 120;    // a held speed is sent again this often
  static constexpr int64_t kHoldMs = 10'000;  // a speed the title stopped changing is held this long
  static constexpr int64_t kNotYet = std::numeric_limits<int64_t>::max();

  struct Speeds {
    uint16_t left = 0;   // the heavy, low-frequency motor
    uint16_t right = 0;  // the light, high-frequency motor
    bool operator==(const Speeds&) const = default;
    bool AtRest() const { return !left && !right; }
  };

  // A band's amplitude (0 to 1) for a motor speed: in proportion.
  static float AmplitudeOf(uint16_t speed) { return float(speed) / 65535.0f; }

  // A motor speed at the player's vibration strength (a percentage; below 0 is 0, above 100 is 100): in proportion,
  // and a speed the title asks for is not rounded down to rest unless the strength is 0.
  static uint16_t AtStrength(uint16_t speed, int percent) {
    const uint32_t p = uint32_t(std::clamp(percent, 0, 100));
    const uint32_t scaled = (uint32_t(speed) * p + 50) / 100;
    return uint16_t(scaled || !speed || !p ? scaled : 1);
  }

  // The two bands of a pad whose actuator has a low and a high resonance (HD rumble: about 160 and 320 Hz) for the two
  // motors. The high band is what is heard (the owner: "he can hear it"), so the light motor goes mostly to the low
  // band (kLightInLow of its amplitude, added to the heavy motor's) and only kLightInHigh of it to the high band:
  // the high band is never above a quarter of what the light motor asks, and both still follow the speeds.
  static constexpr float kLightInLow = 0.5f;
  static constexpr float kLightInHigh = 0.25f;
  struct Bands {
    float low = 0, high = 0;
  };
  static Bands BandsOf(const Speeds& speeds) {
    const float heavy = AmplitudeOf(speeds.left), light = AmplitudeOf(speeds.right);
    return {std::min(1.0f, heavy + kLightInLow * light), kLightInHigh * light};
  }

  // The title's speeds at `now`.
  void Set(int64_t now, uint16_t left, uint16_t right) {
    const Speeds asked{left, right};
    if (asked == target_) return;
    target_ = asked;
    set_at_ = now;
    expired_ = false;
  }

  // True with the speeds to send at `now`; false: nothing to send.
  bool Poll(int64_t now, Speeds* send) {
    if (!expired_ && !target_.AtRest() && now - set_at_ >= kHoldMs) expired_ = true;
    const Speeds want = expired_ ? Speeds{} : target_;
    bool due;
    if (want.AtRest()) {
      due = !playing_.AtRest();
    } else if (playing_.AtRest() || want.left > playing_.left || want.right > playing_.right) {
      due = true;
    } else if (want != playing_) {
      due = now - sent_at_ >= kStepMs;
    } else {
      due = now - sent_at_ >= kRenewMs;
    }
    if (!due) return false;
    playing_ = want;
    sent_at_ = now;
    *send = want;
    return true;
  }

  // When Poll() next has something to send without a new Set(); kNotYet: never.
  int64_t NextAt() const {
    if (expired_ || target_.AtRest()) return playing_.AtRest() ? kNotYet : sent_at_;
    if (playing_.AtRest() || target_.left > playing_.left || target_.right > playing_.right) return sent_at_;
    if (target_ != playing_) return sent_at_ + kStepMs;
    return std::min(sent_at_ + kRenewMs, set_at_ + kHoldMs);
  }

  // The pause: at rest, nothing playing. The caller stops the pad.
  void Reset() {
    target_ = {};
    playing_ = {};
    expired_ = false;
  }

  const Speeds& target() const { return target_; }
  const Speeds& playing() const { return playing_; }

 private:
  Speeds target_;         // what the title asks for
  Speeds playing_;        // what the pad was last sent
  int64_t sent_at_ = 0;   // when that was sent
  int64_t set_at_ = 0;    // when the title last changed its speeds
  bool expired_ = false;  // held for kHoldMs: let go until the title changes it
};

}  // namespace rex::input
