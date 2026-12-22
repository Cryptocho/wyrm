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
  struct Time final {
    long double seconds = 0.0L;
    long double correction = 0.0L;
    long double uncertainty = 0.0L;

    void add(long double delta) noexcept;
    void append(double duration) noexcept;
    [[nodiscard]] bool atBoundary(double minimumDuration) const noexcept;
  };

  std::vector<Rect> frames_;
  std::vector<double> frameDurations_;
  Time duration_;
  double minimumDuration_ = 0.0;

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
  void advanceFrame() noexcept;

  SpriteClip clip_;
  PlaybackMode mode_;
  SpriteClip::Time cycle_;
  SpriteClip::Time frameTime_;
  std::size_t frameIndex_ = 0;
  bool reversing_ = false;
  bool playing_ = true;
  bool finished_ = false;
};

}  // namespace wyrm::render2d
