#pragma once

#include <wyrm/core/extent.hpp>
#include <wyrm/render2d/types.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace wyrm::render2d {

enum class PlaybackMode : std::uint8_t {
  Once,
  Loop,
  PingPong,
};

// A texture-independent sequence of source rectangles and their display times.
class SpriteClip final {
 public:
  SpriteClip(std::span<const Rect> frames, double frameDuration);
  SpriteClip(std::span<const Rect> frames, std::span<const double> frameDurations);

  // Grid indices are row-major. With no index list, every complete cell is selected.
  [[nodiscard]] static SpriteClip grid(core::Extent2D sheetExtent, core::Extent2D frameExtent,
                                       double frameDuration);
  [[nodiscard]] static SpriteClip grid(core::Extent2D sheetExtent, core::Extent2D frameExtent,
                                       std::span<const std::uint32_t> rowMajorIndices,
                                       double frameDuration);

  [[nodiscard]] std::span<const Rect> frames() const noexcept;
  [[nodiscard]] std::span<const double> frameDurations() const noexcept;

 private:
  struct Timeline final {
    std::vector<long double> cumulative{0.0L};
    std::vector<long double> roundingErrors{0.0L};
    long double minimumDuration = 0.0L;

    void reserve(std::size_t boundaryCount);
    void append(double duration);
    [[nodiscard]] long double duration() const noexcept;
    [[nodiscard]] long double tolerance(long double cycleCount = 1.0L) const noexcept;
    [[nodiscard]] std::size_t frameAt(long double& time,
                                      long double extraTolerance = 0.0L) const noexcept;
  };

  std::vector<Rect> frames_;
  std::vector<double> frameDurations_;
  Timeline timeline_;

  friend class SpriteAnimation;
};

// Advances only through update(); use currentFrame() as SpriteDraw::source.
// Querying or drawing the current frame is side-effect free.
class SpriteAnimation final {
 public:
  explicit SpriteAnimation(SpriteClip clip, PlaybackMode mode = PlaybackMode::Loop);

  void update(double elapsedSeconds);
  void pause() noexcept;
  void resume() noexcept;
  void restart() noexcept;

  [[nodiscard]] std::size_t frameIndex() const noexcept;
  [[nodiscard]] const Rect& currentFrame() const noexcept;
  [[nodiscard]] bool isPlaying() const noexcept;
  [[nodiscard]] bool isFinished() const noexcept;

 private:
  SpriteClip clip_;
  PlaybackMode mode_;
  std::vector<std::size_t> pingPongFrames_;
  SpriteClip::Timeline pingPongTimeline_;
  long double time_ = 0.0;
  std::size_t frameIndex_ = 0;
  bool playing_ = true;
  bool finished_ = false;
};

}  // namespace wyrm::render2d
