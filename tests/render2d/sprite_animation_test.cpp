#include <wyrm/render2d/sprite_animation.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

void require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

template <typename Function>
void requireThrows(Function&& function, std::string_view message) {
  try {
    function();
  } catch (const std::invalid_argument&) {
    return;
  }
  throw std::runtime_error(std::string(message));
}

void requireFrame(const wyrm::render2d::SpriteAnimation& animation, std::size_t index) {
  require(animation.frameIndex() == index, "animation selected the wrong frame");
}

}  // namespace

int main() {
  try {
    using wyrm::core::Extent2D;
    using wyrm::render2d::PlaybackMode;
    using wyrm::render2d::Rect;
    using wyrm::render2d::SpriteAnimation;
    using wyrm::render2d::SpriteClip;

    const auto grid = SpriteClip::grid({6, 4}, {2, 2}, 0.25);
    require(grid.frames().size() == 6, "grid clip must include every complete cell");
    require(grid.frames()[4].x == 2.0f && grid.frames()[4].y == 2.0f,
            "grid frames must use row-major source rectangles");
    constexpr std::array<std::uint32_t, 3> selected{{5, 1, 3}};
    const auto selectedGrid = SpriteClip::grid({6, 4}, {2, 2}, selected, 0.1);
    require(selectedGrid.frames()[0].x == 4.0f && selectedGrid.frames()[0].y == 2.0f &&
                selectedGrid.frames()[1].x == 2.0f && selectedGrid.frames()[1].y == 0.0f,
            "selected grid indices must preserve the requested frame order");

    constexpr std::array<Rect, 3> frames{{{0, 0, 8, 8}, {8, 0, 8, 8}, {16, 0, 8, 8}}};
    constexpr std::array<double, 3> durations{{0.25, 0.5, 0.75}};
    SpriteAnimation once(SpriteClip(frames, durations), PlaybackMode::Once);
    requireFrame(once, 0);
    once.update(0.25);
    requireFrame(once, 1);
    once.pause();
    once.update(0.75);
    requireFrame(once, 1);
    require(!once.isPlaying() && !once.isFinished(), "pausing must retain frame and elapsed time");
    once.resume();
    once.update(0.75);
    requireFrame(once, 2);
    require(!once.isFinished(), "the final frame remains active for its own duration");
    once.update(0.5);
    require(once.isFinished() && !once.isPlaying(), "one-shot animation must finish after its last duration");
    once.resume();
    require(once.isFinished(), "resuming a finished one-shot must not restart it");
    once.restart();
    requireFrame(once, 0);
    require(once.isPlaying() && !once.isFinished(), "restart must reset and start playback");

    SpriteAnimation loop(SpriteClip(frames, 0.5), PlaybackMode::Loop);
    loop.update(0.5);
    requireFrame(loop, 1);
    loop.update(0.5);
    requireFrame(loop, 2);
    loop.update(1.5);
    requireFrame(loop, 2);
    loop.update(1.0e12);
    require(loop.frameIndex() < frames.size() && loop.isPlaying() && !loop.isFinished(),
            "large loop updates must be bounded and keep playback active");

    SpriteAnimation pingPong(SpriteClip(frames, 1.0), PlaybackMode::PingPong);
    pingPong.update(2.0);
    requireFrame(pingPong, 2);
    pingPong.update(1.0);
    requireFrame(pingPong, 1);
    pingPong.update(1.0);
    requireFrame(pingPong, 0);
    pingPong.update(4.0e12);
    requireFrame(pingPong, 0);
    require(pingPong.isPlaying() && !pingPong.isFinished(),
            "ping-pong playback must reverse without repeating endpoints or finishing");

    constexpr std::array<Rect, 1> singleFrame{{{1, 2, 3, 4}}};
    SpriteAnimation single(SpriteClip(singleFrame, 0.1), PlaybackMode::PingPong);
    single.update(1.0e20);
    requireFrame(single, 0);
    require(!single.isFinished(), "single-frame looping clips must remain on their only frame");

    SpriteAnimation justBeforeBoundary(SpriteClip(frames, 0.25), PlaybackMode::Loop);
    const double beforeQuarter = std::nextafter(0.25, 0.0);
    justBeforeBoundary.update(beforeQuarter);
    requireFrame(justBeforeBoundary, 0);
    justBeforeBoundary.update(0.25 - beforeQuarter);
    requireFrame(justBeforeBoundary, 1);
    justBeforeBoundary.update(7.5);
    justBeforeBoundary.update(beforeQuarter);
    requireFrame(justBeforeBoundary, 1);

    constexpr double duration = 0.375;
    const double above = std::nextafter(duration, 1.0);
    const double below = std::nextafter(duration, 0.0);
    for (const double first : {0.0, 0.3125}) {
      SpriteAnimation adjacent(SpriteClip(frames, duration), PlaybackMode::Loop);
      adjacent.update(first);
      adjacent.update(above - first);
      requireFrame(adjacent, 1);
      adjacent.update(below);  // The positive remainder makes exactly two frames.
      requireFrame(adjacent, 2);
    }

    constexpr std::array longCycle{0.5, 0.5, 0x1p-70};
    for (const double first : {0.0, 0x1p51}) {
      SpriteAnimation large(SpriteClip(frames, longCycle), PlaybackMode::Loop);
      large.update(first);
      large.update(0x1p52 - first);
      requireFrame(large, 1);
      // After 2^52 - 1 complete cycles, the short frames have consumed
      // (2^52 - 1) * 2^-70 seconds. Restore exactly that much to reach frame 2.
      large.update(0x1p-18 - 0x1p-70);
      requireFrame(large, 2);
      large.update(0x1p-70);
      requireFrame(large, 0);
    }

    // Use an integer tick clock as the oracle, independently of the way
    // seconds are partitioned and rounded for each animation.
    for (const auto mode : {PlaybackMode::Once, PlaybackMode::Loop, PlaybackMode::PingPong}) {
      for (const double rate : {10.0, 60.0, 99.0, 1000.0, 10000.0}) {
        const SpriteClip clip(frames, 1.0 / rate);
        for (const int ticks : {1, 2, 3, 7, 11, 15, 17, 44}) {
          SpriteAnimation direct(clip, mode);
          direct.update(ticks / rate);
          SpriteAnimation split(clip, mode);
          for (int tick = 0; tick < ticks; ++tick) {
            split.update(1.0 / rate);
          }
          SpriteAnimation uneven(clip, mode);
          uneven.update(0.5 / rate);
          uneven.update((ticks - 0.5) / rate);

          constexpr std::array<std::size_t, 4> pingPongOrder{0, 1, 2, 1};
          std::size_t expected = ticks % 3;
          if (mode == PlaybackMode::Once) {
            expected = ticks < 3 ? ticks : 2;
          } else if (mode == PlaybackMode::PingPong) {
            expected = pingPongOrder[ticks % 4];
          }
          for (const auto* animation : {&direct, &split, &uneven}) {
            requireFrame(*animation, expected);
            require(animation->isFinished() == (mode == PlaybackMode::Once && ticks >= 3),
                    "partitioning ticks must preserve completion at the last boundary");
          }
        }
      }

      constexpr std::array mixedDurations{1.0, 1e-16, 1.0};
      SpriteAnimation mixed(SpriteClip(frames, mixedDurations), mode);
      mixed.update(1.0);
      requireFrame(mixed, 1);
      mixed.update(5e-17);
      requireFrame(mixed, 1);
      mixed.update(5e-17);
      requireFrame(mixed, 2);
      require(mixed.isPlaying(), "the last frame must retain its whole duration");
      mixed.update(1.0);
      if (mode == PlaybackMode::PingPong) {
        requireFrame(mixed, 1);
        mixed.update(1e-16);
      }
      requireFrame(mixed, mode == PlaybackMode::Once ? 2 : 0);
      require(mixed.isFinished() == (mode == PlaybackMode::Once),
              "short frames must not change playback mode or completion");
    }

    constexpr std::array shortTailDurations{0.5, 0.5, 1e-16};
    SpriteAnimation shortTail(SpriteClip(frames, shortTailDurations), PlaybackMode::Once);
    shortTail.update(1.0);
    requireFrame(shortTail, 2);
    require(!shortTail.isFinished(), "a short final frame must not be skipped");
    shortTail.update(1e-16);
    require(shortTail.isFinished(), "a short final frame must expire after its own duration");

    constexpr std::array variableDurations{0.1, 0.2, 0.3};
    SpriteAnimation variable(SpriteClip(frames, variableDurations), PlaybackMode::PingPong);
    variable.update(2.2);  // Two full cycles, then the start of the reverse leg.
    requireFrame(variable, 1);
    variable.update(0.2);
    requireFrame(variable, 0);

    SpriteAnimation decimalLoopDirect(SpriteClip(frames, 0.1), PlaybackMode::Loop);
    decimalLoopDirect.update(0.3);
    SpriteAnimation decimalLoopSplit(SpriteClip(frames, 0.1), PlaybackMode::Loop);
    decimalLoopSplit.update(0.1);
    decimalLoopSplit.update(0.1);
    decimalLoopSplit.update(0.1);
    requireFrame(decimalLoopDirect, 0);
    requireFrame(decimalLoopSplit, decimalLoopDirect.frameIndex());

    SpriteAnimation decimalLoopTwoCyclesDirect(SpriteClip(frames, 0.1), PlaybackMode::Loop);
    decimalLoopTwoCyclesDirect.update(0.6);
    SpriteAnimation decimalLoopTwoCyclesSplit(SpriteClip(frames, 0.1), PlaybackMode::Loop);
    decimalLoopTwoCyclesSplit.update(0.3);
    decimalLoopTwoCyclesSplit.update(0.3);
    requireFrame(decimalLoopTwoCyclesDirect, 0);
    requireFrame(decimalLoopTwoCyclesSplit, decimalLoopTwoCyclesDirect.frameIndex());

    SpriteAnimation decimalLoopRemainderDirect(SpriteClip(frames, 0.1), PlaybackMode::Loop);
    decimalLoopRemainderDirect.update(0.65);
    SpriteAnimation decimalLoopRemainderSplit(SpriteClip(frames, 0.1), PlaybackMode::Loop);
    decimalLoopRemainderSplit.update(0.3);
    decimalLoopRemainderSplit.update(0.35);
    requireFrame(decimalLoopRemainderDirect, 0);
    requireFrame(decimalLoopRemainderSplit, decimalLoopRemainderDirect.frameIndex());

    SpriteAnimation decimalLoopRemovedCyclesDirect(SpriteClip(frames, 0.1), PlaybackMode::Loop);
    decimalLoopRemovedCyclesDirect.update(0.7);
    SpriteAnimation decimalLoopRemovedCyclesSplit(SpriteClip(frames, 0.1), PlaybackMode::Loop);
    decimalLoopRemovedCyclesSplit.update(0.3);
    decimalLoopRemovedCyclesSplit.update(0.3);
    decimalLoopRemovedCyclesSplit.update(0.1);
    requireFrame(decimalLoopRemovedCyclesDirect, 1);
    requireFrame(decimalLoopRemovedCyclesSplit, decimalLoopRemovedCyclesDirect.frameIndex());
    decimalLoopRemovedCyclesDirect.update(0.1);
    decimalLoopRemovedCyclesSplit.update(0.1);
    requireFrame(decimalLoopRemovedCyclesDirect, 2);
    requireFrame(decimalLoopRemovedCyclesSplit, decimalLoopRemovedCyclesDirect.frameIndex());

    SpriteAnimation decimalOnceDirect(SpriteClip(frames, 0.1), PlaybackMode::Once);
    decimalOnceDirect.update(0.3);
    SpriteAnimation decimalOnceSplit(SpriteClip(frames, 0.1), PlaybackMode::Once);
    decimalOnceSplit.update(0.1);
    decimalOnceSplit.update(0.1);
    decimalOnceSplit.update(0.1);
    require(decimalOnceDirect.isFinished() && decimalOnceSplit.isFinished(),
            "direct and partitioned decimal updates must finish at the same boundary");
    requireFrame(decimalOnceDirect, 2);
    requireFrame(decimalOnceSplit, decimalOnceDirect.frameIndex());

    SpriteAnimation decimalPingPongDirect(SpriteClip(frames, 0.1), PlaybackMode::PingPong);
    decimalPingPongDirect.update(0.3);
    SpriteAnimation decimalPingPongSplit(SpriteClip(frames, 0.1), PlaybackMode::PingPong);
    decimalPingPongSplit.update(0.1);
    decimalPingPongSplit.update(0.2);
    requireFrame(decimalPingPongDirect, 1);
    requireFrame(decimalPingPongSplit, decimalPingPongDirect.frameIndex());

    SpriteAnimation pingPongIntermediate(SpriteClip(frames, 0.1), PlaybackMode::PingPong);
    pingPongIntermediate.update(0.2);
    requireFrame(pingPongIntermediate, 2);
    pingPongIntermediate.update(0.1);
    requireFrame(pingPongIntermediate, 1);

    SpriteAnimation pingPongRemainderDirect(SpriteClip(frames, 0.1), PlaybackMode::PingPong);
    pingPongRemainderDirect.update(0.35);
    SpriteAnimation pingPongRemainderSplit(SpriteClip(frames, 0.1), PlaybackMode::PingPong);
    pingPongRemainderSplit.update(0.3);
    pingPongRemainderSplit.update(0.05);
    requireFrame(pingPongRemainderDirect, 1);
    requireFrame(pingPongRemainderSplit, pingPongRemainderDirect.frameIndex());

    SpriteAnimation decimalOnce(SpriteClip(frames, 0.1), PlaybackMode::Once);
    decimalOnce.update(0.1);
    decimalOnce.update(0.21);
    require(decimalOnce.isFinished() && decimalOnce.frameIndex() == 2,
            "partitioned decimal time must finish a one-shot at its final frame boundary");

    requireThrows([] { SpriteClip empty({}, 0.1); }, "empty clips must be rejected");
    requireThrows([&] { SpriteClip invalid(frames, 0.0); },
                  "non-positive frame durations must be rejected");
    constexpr std::array<Rect, 1> negativeSource{{{-1, 0, 1, 1}}};
    requireThrows([&] { SpriteClip invalid(negativeSource, 0.1); },
                  "explicit source rectangles must have non-negative coordinates");
    const std::array<Rect, 1> nonFiniteSource{{
        {0, 0, std::numeric_limits<float>::infinity(), 1},
    }};
    requireThrows([&] { SpriteClip invalid(nonFiniteSource, 0.1); },
                  "explicit source rectangles must have finite dimensions");
    constexpr std::array<std::uint32_t, 1> invalidIndex{{6}};
    requireThrows([&] { (void)SpriteClip::grid({6, 4}, {2, 2}, invalidIndex, 0.1); },
                  "out-of-sheet grid indices must be rejected");
    requireThrows([&] { once.update(-0.1); }, "negative elapsed time must be rejected");
    requireThrows([&] { (void)SpriteClip::grid(Extent2D{0, 4}, {2, 2}, 0.1); },
                  "empty sprite sheets must be rejected");

    std::cout << "Sprite animation CPU tests passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Sprite animation CPU tests failed: " << error.what() << '\n';
    return 1;
  }
}
