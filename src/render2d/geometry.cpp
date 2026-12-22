#include "geometry.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <string>
#include <utility>

namespace wyrm::render2d::detail {
namespace {

constexpr double kTau = 2.0 * std::numbers::pi_v<double>;
constexpr double kMiterLimit = 4.0;
constexpr std::uint32_t kMaximumSegments = 4096;

struct Point final {
  double x;
  double y;
};

Point asPoint(glm::vec2 value) { return {static_cast<double>(value.x), static_cast<double>(value.y)}; }

glm::vec2 asVector(Point value) {
  if (!std::isfinite(value.x) || !std::isfinite(value.y) ||
      std::abs(value.x) > std::numeric_limits<float>::max() ||
      std::abs(value.y) > std::numeric_limits<float>::max()) {
    throw std::invalid_argument("shape tessellation produced a non-finite vertex");
  }
  return {static_cast<float>(value.x), static_cast<float>(value.y)};
}

Point operator+(Point lhs, Point rhs) { return {lhs.x + rhs.x, lhs.y + rhs.y}; }
Point operator-(Point lhs, Point rhs) { return {lhs.x - rhs.x, lhs.y - rhs.y}; }
Point operator*(Point point, double scale) { return {point.x * scale, point.y * scale}; }

double dot(Point lhs, Point rhs) { return lhs.x * rhs.x + lhs.y * rhs.y; }
double cross(Point lhs, Point rhs) { return lhs.x * rhs.y - lhs.y * rhs.x; }
double length(Point point) { return std::hypot(point.x, point.y); }
bool samePoint(Point lhs, Point rhs) { return lhs.x == rhs.x && lhs.y == rhs.y; }
bool isFinite(glm::vec2 point) { return std::isfinite(point.x) && std::isfinite(point.y); }

void validateSegments(std::uint32_t segments, std::uint32_t minimum, const char* shape) {
  if (segments < minimum || segments > kMaximumSegments) {
    throw std::invalid_argument(std::string(shape) + " segment count must be in [" +
                                std::to_string(minimum) + ", " +
                                std::to_string(kMaximumSegments) + "]");
  }
}

std::uint32_t minimumSegmentsForSweep(float sweepRadians) {
  return static_cast<std::uint32_t>(
             std::floor(std::abs(static_cast<double>(sweepRadians)) / std::numbers::pi_v<double>)) +
         1U;
}

void validateRect(Rect rectangle, const char* shape) {
  if (!std::isfinite(rectangle.x) || !std::isfinite(rectangle.y) ||
      !std::isfinite(rectangle.width) || !std::isfinite(rectangle.height) ||
      rectangle.width <= 0.0f || rectangle.height <= 0.0f) {
    throw std::invalid_argument(std::string(shape) + " requires a finite rectangle with positive dimensions");
  }
  const double right = static_cast<double>(rectangle.x) + rectangle.width;
  const double bottom = static_cast<double>(rectangle.y) + rectangle.height;
  if (!std::isfinite(right) || !std::isfinite(bottom) ||
      std::abs(right) > std::numeric_limits<float>::max() ||
      std::abs(bottom) > std::numeric_limits<float>::max()) {
    throw std::invalid_argument(std::string(shape) + " rectangle edges must be representable as floats");
  }
}

void validateThickness(float thickness, const char* shape) {
  if (!std::isfinite(thickness) || thickness <= 0.0f) {
    throw std::invalid_argument(std::string(shape) + " thickness must be finite and positive");
  }
}

void addTriangle(TriangleMesh& mesh, glm::vec2 a, glm::vec2 b, glm::vec2 c) {
  const double areaTwice = cross(asPoint(b) - asPoint(a), asPoint(c) - asPoint(a));
  if (std::isfinite(areaTwice) && areaTwice != 0.0) {
    mesh.push_back({a, b, c});
  }
}

void addQuad(TriangleMesh& mesh, glm::vec2 a, glm::vec2 b, glm::vec2 c, glm::vec2 d) {
  addTriangle(mesh, a, b, c);
  addTriangle(mesh, c, d, a);
}

std::vector<glm::vec2> cleanConsecutive(std::span<const glm::vec2> points) {
  std::vector<glm::vec2> cleaned;
  cleaned.reserve(points.size());
  for (const glm::vec2 point : points) {
    if (!isFinite(point)) {
      throw std::invalid_argument("shape points must be finite");
    }
    if (cleaned.empty() || cleaned.back() != point) {
      cleaned.push_back(point);
    }
  }
  return cleaned;
}

TriangleMesh fillConvex(std::span<const glm::vec2> points) {
  TriangleMesh mesh;
  if (points.size() < 3) {
    return mesh;
  }
  mesh.reserve(points.size() - 2);
  for (std::size_t i = 1; i + 1 < points.size(); ++i) {
    addTriangle(mesh, points[0], points[i], points[i + 1]);
  }
  return mesh;
}

std::vector<glm::vec2> convexPolygon(std::span<const glm::vec2> points) {
  std::vector<glm::vec2> cleaned = cleanConsecutive(points);
  if (cleaned.size() > 1 && cleaned.front() == cleaned.back()) {
    cleaned.pop_back();
  }

  if (cleaned.size() < 3) {
    return {};
  }

  double signedAreaTwice = 0.0;
  for (std::size_t i = 0; i < cleaned.size(); ++i) {
    const Point current = asPoint(cleaned[i]);
    const Point next = asPoint(cleaned[(i + 1) % cleaned.size()]);
    signedAreaTwice += cross(current, next);
  }
  if (signedAreaTwice == 0.0) {
    return {};
  }
  const double orientation = signedAreaTwice > 0.0 ? 1.0 : -1.0;

  double turnSum = 0.0;
  for (std::size_t i = 0; i < cleaned.size(); ++i) {
    const Point previous = asPoint(cleaned[(i + cleaned.size() - 1) % cleaned.size()]);
    const Point current = asPoint(cleaned[i]);
    const Point next = asPoint(cleaned[(i + 1) % cleaned.size()]);
    const Point incoming = current - previous;
    const Point outgoing = next - current;
    const double turn = cross(incoming, outgoing);
    const double direction = dot(incoming, outgoing);
    if (orientation * turn < 0.0 || (turn == 0.0 && direction <= 0.0)) {
      throw std::invalid_argument("polygon vertices must describe a convex boundary in order");
    }
    turnSum += std::atan2(turn, direction);
  }
  if (std::abs(turnSum - orientation * kTau) > 1.0e-4) {
    throw std::invalid_argument("polygon vertices must describe a convex boundary in order");
  }
  return cleaned;
}

bool makeInsetPolygon(std::span<const glm::vec2> outer, double thickness,
                      std::vector<glm::vec2>& inner) {
  const std::size_t count = outer.size();
  if (count < 3) {
    return false;
  }

  double signedAreaTwice = 0.0;
  for (std::size_t i = 0; i < count; ++i) {
    signedAreaTwice += cross(asPoint(outer[i]), asPoint(outer[(i + 1) % count]));
  }
  if (signedAreaTwice == 0.0) {
    return false;
  }
  const double orientation = signedAreaTwice > 0.0 ? 1.0 : -1.0;

  std::vector<Point> directions(count);
  std::vector<Point> normals(count);
  for (std::size_t i = 0; i < count; ++i) {
    const Point edge = asPoint(outer[(i + 1) % count]) - asPoint(outer[i]);
    const double edgeLength = length(edge);
    if (edgeLength == 0.0) {
      return false;
    }
    directions[i] = edge * (1.0 / edgeLength);
    normals[i] = {-orientation * directions[i].y, orientation * directions[i].x};
  }

  inner.clear();
  inner.reserve(count);
  for (std::size_t i = 0; i < count; ++i) {
    const std::size_t previousEdge = (i + count - 1) % count;
    const Point directionIn = directions[previousEdge];
    const Point directionOut = directions[i];
    const Point normalIn = normals[previousEdge];
    const Point normalOut = normals[i];
    const double denominator = cross(directionIn, directionOut);
    Point inset{};
    if (std::abs(denominator) <= 1.0e-12) {
      if (dot(normalIn, normalOut) <= 0.0) {
        return false;
      }
      inset = asPoint(outer[i]) + normalIn * thickness;
    } else {
      const Point lineIn = asPoint(outer[i]) + normalIn * thickness;
      const Point lineOut = asPoint(outer[i]) + normalOut * thickness;
      const double distance = cross(lineOut - lineIn, directionOut) / denominator;
      inset = lineIn + directionIn * distance;
    }
    const double maximum = std::numeric_limits<float>::max();
    if (!std::isfinite(inset.x) || !std::isfinite(inset.y) || std::abs(inset.x) > maximum ||
        std::abs(inset.y) > maximum) {
      return false;
    }
    inner.emplace_back(static_cast<float>(inset.x), static_cast<float>(inset.y));
  }

  double innerAreaTwice = 0.0;
  for (std::size_t i = 0; i < count; ++i) {
    const Point outerEdge = asPoint(outer[(i + 1) % count]) - asPoint(outer[i]);
    const Point innerEdge = asPoint(inner[(i + 1) % count]) - asPoint(inner[i]);
    // Each inset edge is parallel to its source edge. A non-positive projection
    // means the offset loop has collapsed or folded back on itself.
    if (dot(outerEdge, innerEdge) <= 0.0) {
      return false;
    }
    innerAreaTwice += cross(asPoint(inner[i]), asPoint(inner[(i + 1) % count]));
  }
  return orientation * innerAreaTwice > 0.0;
}

TriangleMesh ringBetween(std::span<const glm::vec2> outer, std::span<const glm::vec2> inner) {
  TriangleMesh mesh;
  if (outer.size() != inner.size() || outer.size() < 3) {
    return mesh;
  }
  mesh.reserve(outer.size() * 2);
  for (std::size_t i = 0; i < outer.size(); ++i) {
    const std::size_t next = (i + 1) % outer.size();
    addQuad(mesh, outer[i], outer[next], inner[next], inner[i]);
  }
  return mesh;
}

using Polygon = std::vector<Point>;

double signedAreaTwice(std::span<const Point> points) {
  double area = 0.0;
  for (std::size_t i = 0; i < points.size(); ++i) {
    area += cross(points[i], points[(i + 1) % points.size()]);
  }
  return area;
}

Polygon cleanPolygon(Polygon points) {
  Polygon cleaned;
  cleaned.reserve(points.size());
  for (const Point point : points) {
    if (cleaned.empty() || !samePoint(cleaned.back(), point)) {
      cleaned.push_back(point);
    }
  }
  if (cleaned.size() > 1 && samePoint(cleaned.front(), cleaned.back())) {
    cleaned.pop_back();
  }
  return cleaned;
}

bool hasArea(std::span<const Point> polygon) {
  return polygon.size() >= 3 && signedAreaTwice(polygon) != 0.0;
}

Polygon clipHalfPlane(std::span<const Point> subject, Point lineStart, Point lineEnd,
                      bool keepInside) {
  Polygon clipped;
  if (subject.empty()) {
    return clipped;
  }
  clipped.reserve(subject.size() + 1);
  const Point edge = lineEnd - lineStart;
  const auto side = [edge, lineStart](Point point) { return cross(edge, point - lineStart); };
  const auto isKept = [keepInside, &side](Point point) {
    const double distance = side(point);
    return keepInside ? distance >= 0.0 : distance < 0.0;
  };

  Point previous = subject.back();
  double previousSide = side(previous);
  bool previousKept = isKept(previous);
  for (const Point current : subject) {
    const double currentSide = side(current);
    const bool currentKept = isKept(current);
    if (previousKept != currentKept) {
      const double denominator = previousSide - currentSide;
      if (denominator != 0.0) {
        const double fraction = std::clamp(previousSide / denominator, 0.0, 1.0);
        clipped.push_back(previous + (current - previous) * fraction);
      }
    }
    if (currentKept) {
      clipped.push_back(current);
    }
    previous = current;
    previousSide = currentSide;
    previousKept = currentKept;
  }
  return cleanPolygon(std::move(clipped));
}

std::vector<Polygon> subtractConvex(std::span<const Point> subject,
                                    std::span<const Point> clip) {
  std::vector<Polygon> outsidePieces;
  if (!hasArea(subject)) {
    return outsidePieces;
  }
  if (!hasArea(clip)) {
    outsidePieces.emplace_back(subject.begin(), subject.end());
    return outsidePieces;
  }

  Polygon normalizedClip(clip.begin(), clip.end());
  if (signedAreaTwice(normalizedClip) < 0.0) {
    std::reverse(normalizedClip.begin(), normalizedClip.end());
  }
  Polygon remainder(subject.begin(), subject.end());
  for (std::size_t i = 0; i < normalizedClip.size() && hasArea(remainder); ++i) {
    const Point lineStart = normalizedClip[i];
    const Point lineEnd = normalizedClip[(i + 1) % normalizedClip.size()];
    Polygon outside = clipHalfPlane(remainder, lineStart, lineEnd, false);
    if (hasArea(outside)) {
      outsidePieces.push_back(std::move(outside));
    }
    remainder = clipHalfPlane(remainder, lineStart, lineEnd, true);
  }
  return outsidePieces;
}

Polygon segmentRectangle(glm::vec2 from, glm::vec2 to, double halfThickness) {
  const Point start = asPoint(from);
  const Point end = asPoint(to);
  const Point direction = end - start;
  const double segmentLength = length(direction);
  if (segmentLength == 0.0) {
    return {};
  }
  const Point normal{-direction.y / segmentLength * halfThickness,
                     direction.x / segmentLength * halfThickness};
  Polygon rectangle{start + normal, end + normal, end - normal, start - normal};
  if (signedAreaTwice(rectangle) < 0.0) {
    std::reverse(rectangle.begin(), rectangle.end());
  }
  return rectangle;
}

Polygon outerJoin(Point vertex, Point incoming, Point outgoing, double halfThickness) {
  const Point incomingEdge = vertex - incoming;
  const Point outgoingEdge = outgoing - vertex;
  const Point incomingDirection = incomingEdge * (1.0 / length(incomingEdge));
  const Point outgoingDirection = outgoingEdge * (1.0 / length(outgoingEdge));
  const double turn = cross(incomingDirection, outgoingDirection);
  if (std::abs(turn) <= 1.0e-12) {
    return {};
  }

  const double outerSide = turn > 0.0 ? -1.0 : 1.0;
  const Point incomingNormal{-incomingDirection.y * outerSide,
                             incomingDirection.x * outerSide};
  const Point outgoingNormal{-outgoingDirection.y * outerSide,
                             outgoingDirection.x * outerSide};
  const Point incomingOuter = vertex + incomingNormal * halfThickness;
  const Point outgoingOuter = vertex + outgoingNormal * halfThickness;
  const double alongIncoming =
      cross(outgoingOuter - incomingOuter, outgoingDirection) / turn;
  const Point miter = incomingOuter + incomingDirection * alongIncoming;
  const double miterRatio = length(miter - vertex) / halfThickness;
  Polygon join;
  if (std::isfinite(miterRatio) && miterRatio <= kMiterLimit) {
    join = {vertex, incomingOuter, miter, outgoingOuter};
  } else {
    // A bevel keeps near-reversals bounded instead of extending a long miter.
    join = {vertex, incomingOuter, outgoingOuter};
  }
  if (signedAreaTwice(join) < 0.0) {
    std::reverse(join.begin(), join.end());
  }
  return join;
}

void appendPolygon(TriangleMesh& mesh, std::span<const Point> polygon) {
  std::vector<glm::vec2> points;
  points.reserve(polygon.size());
  for (const Point point : polygon) {
    points.push_back(asVector(point));
  }
  const TriangleMesh fill = fillConvex(points);
  mesh.insert(mesh.end(), fill.begin(), fill.end());
}

void subtractFrom(std::vector<Polygon>& uncovered, std::span<const Point> cover) {
  std::vector<Polygon> remaining;
  for (const Polygon& candidate : uncovered) {
    std::vector<Polygon> pieces = subtractConvex(candidate, cover);
    remaining.insert(remaining.end(), std::make_move_iterator(pieces.begin()),
                     std::make_move_iterator(pieces.end()));
  }
  uncovered = std::move(remaining);
}

std::vector<glm::vec2> ellipsePoints(glm::vec2 center, glm::vec2 radii,
                                     std::uint32_t segments) {
  std::vector<glm::vec2> points;
  points.reserve(segments);
  for (std::uint32_t i = 0; i < segments; ++i) {
    const double angle = kTau * static_cast<double>(i) / static_cast<double>(segments);
    points.push_back(asVector({static_cast<double>(center.x) + radii.x * std::cos(angle),
                               static_cast<double>(center.y) + radii.y * std::sin(angle)}));
  }
  return points;
}

std::vector<glm::vec2> arcPoints(glm::vec2 center, float radius, float startRadians,
                                 float sweepRadians, std::uint32_t segments) {
  std::vector<glm::vec2> points;
  points.reserve(static_cast<std::size_t>(segments) + 1);
  const bool fullCircle = std::abs(std::abs(static_cast<double>(sweepRadians)) - kTau) <= 1.0e-6;
  for (std::uint32_t i = 0; i <= segments; ++i) {
    const double fraction = static_cast<double>(i) / static_cast<double>(segments);
    const double angle = static_cast<double>(startRadians) + static_cast<double>(sweepRadians) * fraction;
    points.push_back(asVector({static_cast<double>(center.x) + radius * std::cos(angle),
                               static_cast<double>(center.y) + radius * std::sin(angle)}));
  }
  if (fullCircle && points.size() > 1) {
    points.back() = points.front();
  }
  return points;
}

std::vector<glm::vec2> roundedBoundary(Rect rectangle, float radius,
                                       std::uint32_t segmentsPerCorner) {
  const double x0 = rectangle.x;
  const double y0 = rectangle.y;
  const double x1 = x0 + rectangle.width;
  const double y1 = y0 + rectangle.height;
  const double r = std::min(static_cast<double>(radius),
                            std::min(static_cast<double>(rectangle.width),
                                     static_cast<double>(rectangle.height)) * 0.5);
  const std::array<Point, 4> centers{{{x0 + r, y0 + r}, {x1 - r, y0 + r},
                                       {x1 - r, y1 - r}, {x0 + r, y1 - r}}};
  const std::array<double, 4> starts{{std::numbers::pi_v<double>,
                                      1.5 * std::numbers::pi_v<double>, 0.0,
                                      0.5 * std::numbers::pi_v<double>}};
  std::vector<glm::vec2> points;
  points.reserve(4 * (static_cast<std::size_t>(segmentsPerCorner) + 1));
  for (std::size_t corner = 0; corner < centers.size(); ++corner) {
    for (std::uint32_t step = 0; step <= segmentsPerCorner; ++step) {
      const double angle = starts[corner] + 0.5 * std::numbers::pi_v<double> *
                                               static_cast<double>(step) /
                                               static_cast<double>(segmentsPerCorner);
      points.push_back(asVector({centers[corner].x + r * std::cos(angle),
                                 centers[corner].y + r * std::sin(angle)}));
    }
  }
  return points;
}

TriangleMesh fillRoundedBoundary(std::span<const glm::vec2> boundary) {
  const std::vector<glm::vec2> points = cleanConsecutive(boundary);
  if (points.size() < 3) {
    return {};
  }
  Point center{};
  for (const glm::vec2 point : points) {
    center = center + asPoint(point);
  }
  center = center * (1.0 / static_cast<double>(points.size()));
  const glm::vec2 centerPoint = asVector(center);
  TriangleMesh mesh;
  mesh.reserve(points.size());
  for (std::size_t i = 0; i < points.size(); ++i) {
    addTriangle(mesh, centerPoint, points[i], points[(i + 1) % points.size()]);
  }
  return mesh;
}

TriangleMesh roundedOutline(Rect rectangle, float radius, float thickness,
                            std::uint32_t segmentsPerCorner) {
  const double innerWidth = static_cast<double>(rectangle.width) - 2.0 * thickness;
  const double innerHeight = static_cast<double>(rectangle.height) - 2.0 * thickness;
  const std::vector<glm::vec2> outer = roundedBoundary(rectangle, radius, segmentsPerCorner);
  if (innerWidth <= 0.0 || innerHeight <= 0.0) {
    return fillRoundedBoundary(outer);
  }
  const Rect innerRect{static_cast<float>(static_cast<double>(rectangle.x) + thickness),
                       static_cast<float>(static_cast<double>(rectangle.y) + thickness),
                       static_cast<float>(innerWidth), static_cast<float>(innerHeight)};
  const float innerRadius = static_cast<float>(std::max(0.0, static_cast<double>(radius) - thickness));
  const std::vector<glm::vec2> inner = roundedBoundary(innerRect, innerRadius, segmentsPerCorner);
  return ringBetween(outer, inner);
}

std::vector<glm::vec2> simplifyPolyline(std::span<const glm::vec2> points, bool& closed) {
  std::vector<glm::vec2> cleaned = cleanConsecutive(points);
  closed = cleaned.size() > 2 && cleaned.front() == cleaned.back();
  if (closed) {
    cleaned.pop_back();
  }
  return cleaned;
}

}  // namespace

LocalTransform::LocalTransform() { reset(); }

void LocalTransform::reset() {
  stack_.clear();
  stack_.push_back(Affine{});
}

void LocalTransform::push(glm::vec2 translation, float rotationRadians, glm::vec2 scale) {
  if (!isFinite(translation) || !std::isfinite(rotationRadians) || !isFinite(scale)) {
    throw std::invalid_argument("local transform values must be finite");
  }
  if (stack_.empty()) {
    throw std::logic_error("local transform stack has not been initialized");
  }

  const double cosine = std::cos(static_cast<double>(rotationRadians));
  const double sine = std::sin(static_cast<double>(rotationRadians));
  const double localA = cosine * scale.x;
  const double localB = sine * scale.x;
  const double localC = -sine * scale.y;
  const double localD = cosine * scale.y;
  const Affine& parent = stack_.back();
  const double a = static_cast<double>(parent.a) * localA + static_cast<double>(parent.c) * localB;
  const double b = static_cast<double>(parent.b) * localA + static_cast<double>(parent.d) * localB;
  const double c = static_cast<double>(parent.a) * localC + static_cast<double>(parent.c) * localD;
  const double d = static_cast<double>(parent.b) * localC + static_cast<double>(parent.d) * localD;
  const double tx = static_cast<double>(parent.a) * translation.x +
                    static_cast<double>(parent.c) * translation.y + parent.translation.x;
  const double ty = static_cast<double>(parent.b) * translation.x +
                    static_cast<double>(parent.d) * translation.y + parent.translation.y;
  const double maximum = std::numeric_limits<float>::max();
  const std::array<double, 6> values{{a, b, c, d, tx, ty}};
  if (std::any_of(values.begin(), values.end(), [maximum](double value) {
        return !std::isfinite(value) || std::abs(value) > maximum;
      })) {
    throw std::invalid_argument("local transform composition overflows float coordinates");
  }

  stack_.push_back({static_cast<float>(a), static_cast<float>(b), static_cast<float>(c),
                    static_cast<float>(d), {static_cast<float>(tx), static_cast<float>(ty)}});
}

void LocalTransform::pop() {
  if (stack_.size() <= 1) {
    throw std::logic_error("cannot pop the identity local transform");
  }
  stack_.pop_back();
}

glm::vec2 LocalTransform::apply(glm::vec2 point) const {
  if (stack_.empty()) {
    throw std::logic_error("local transform stack has not been initialized");
  }
  const Affine& transform = stack_.back();
  return {transform.a * point.x + transform.c * point.y + transform.translation.x,
          transform.b * point.x + transform.d * point.y + transform.translation.y};
}

TriangleMesh tessellateRoundedRect(Rect rectangle, float radius,
                                   std::uint32_t segmentsPerCorner) {
  validateRect(rectangle, "rounded rectangle");
  if (!std::isfinite(radius) || radius < 0.0f) {
    throw std::invalid_argument("rounded rectangle radius must be finite and non-negative");
  }
  validateSegments(segmentsPerCorner, 1, "rounded rectangle");
  return fillRoundedBoundary(roundedBoundary(rectangle, radius, segmentsPerCorner));
}

TriangleMesh tessellateRoundedRectOutline(Rect rectangle, float radius, float thickness,
                                          std::uint32_t segmentsPerCorner) {
  validateRect(rectangle, "rounded rectangle outline");
  if (!std::isfinite(radius) || radius < 0.0f) {
    throw std::invalid_argument("rounded rectangle radius must be finite and non-negative");
  }
  validateThickness(thickness, "rounded rectangle outline");
  validateSegments(segmentsPerCorner, 1, "rounded rectangle outline");
  return roundedOutline(rectangle, radius, thickness, segmentsPerCorner);
}

TriangleMesh tessellateEllipse(glm::vec2 center, glm::vec2 radii,
                               std::uint32_t segments) {
  if (!isFinite(center) || !isFinite(radii) || radii.x <= 0.0f || radii.y <= 0.0f) {
    throw std::invalid_argument("ellipse requires finite center and positive radii");
  }
  validateSegments(segments, 3, "ellipse");
  const std::vector<glm::vec2> points = ellipsePoints(center, radii, segments);
  TriangleMesh mesh;
  mesh.reserve(segments);
  for (std::uint32_t i = 0; i < segments; ++i) {
    addTriangle(mesh, center, points[i], points[(i + 1) % segments]);
  }
  return mesh;
}

TriangleMesh tessellateEllipseOutline(glm::vec2 center, glm::vec2 radii, float thickness,
                                      std::uint32_t segments) {
  if (!isFinite(center) || !isFinite(radii) || radii.x <= 0.0f || radii.y <= 0.0f) {
    throw std::invalid_argument("ellipse outline requires finite center and positive radii");
  }
  validateThickness(thickness, "ellipse outline");
  validateSegments(segments, 3, "ellipse outline");
  const std::vector<glm::vec2> points = ellipsePoints(center, radii, segments);
  std::vector<glm::vec2> inner;
  if (!makeInsetPolygon(points, thickness, inner)) {
    return fillConvex(points);
  }
  return ringBetween(points, inner);
}

TriangleMesh tessellatePolygon(std::span<const glm::vec2> points) {
  return fillConvex(convexPolygon(points));
}

TriangleMesh tessellatePolygonOutline(std::span<const glm::vec2> points, float thickness) {
  validateThickness(thickness, "polygon outline");
  const std::vector<glm::vec2> outer = convexPolygon(points);
  if (outer.size() < 3) {
    return {};
  }
  std::vector<glm::vec2> inner;
  if (!makeInsetPolygon(outer, thickness, inner)) {
    return fillConvex(outer);
  }
  return ringBetween(outer, inner);
}

TriangleMesh tessellateArc(glm::vec2 center, float radius, float startRadians,
                           float sweepRadians, float thickness, std::uint32_t segments) {
  constexpr double sweepTolerance = 1.0e-6;
  if (!isFinite(center) || !std::isfinite(radius) || radius <= 0.0f ||
      !std::isfinite(startRadians) || !std::isfinite(sweepRadians) ||
      std::abs(static_cast<double>(sweepRadians)) > kTau + sweepTolerance) {
    throw std::invalid_argument("arc requires finite angles, a finite center, positive radius, and at most one turn");
  }
  validateThickness(thickness, "arc");
  validateSegments(segments, minimumSegmentsForSweep(sweepRadians), "arc");
  if (sweepRadians == 0.0f) {
    return {};
  }
  const std::vector<glm::vec2> points =
      arcPoints(center, radius, startRadians, sweepRadians, segments);
  return tessellatePolyline(points, thickness);
}

TriangleMesh tessellateSector(glm::vec2 center, float radius, float startRadians,
                              float sweepRadians, std::uint32_t segments) {
  constexpr double sweepTolerance = 1.0e-6;
  if (!isFinite(center) || !std::isfinite(radius) || radius <= 0.0f ||
      !std::isfinite(startRadians) || !std::isfinite(sweepRadians) ||
      std::abs(static_cast<double>(sweepRadians)) > kTau + sweepTolerance) {
    throw std::invalid_argument("sector requires finite angles, a finite center, positive radius, and at most one turn");
  }
  validateSegments(segments, minimumSegmentsForSweep(sweepRadians), "sector");
  if (sweepRadians == 0.0f) {
    return {};
  }
  const std::vector<glm::vec2> boundary =
      arcPoints(center, radius, startRadians, sweepRadians, segments);
  TriangleMesh mesh;
  mesh.reserve(segments);
  for (std::size_t i = 0; i + 1 < boundary.size(); ++i) {
    addTriangle(mesh, center, boundary[i], boundary[i + 1]);
  }
  return mesh;
}

TriangleMesh tessellatePolyline(std::span<const glm::vec2> points, float thickness) {
  validateThickness(thickness, "polyline");
  bool closed = false;
  const std::vector<glm::vec2> path = simplifyPolyline(points, closed);
  if (path.size() < 2) {
    return {};
  }

  const std::size_t segmentCount = closed ? path.size() : path.size() - 1;
  const double halfThickness = static_cast<double>(thickness) * 0.5;
  TriangleMesh mesh;
  Polygon firstSegment;
  Polygon previousSegment;
  for (std::size_t i = 0; i < segmentCount; ++i) {
    const std::size_t next = (i + 1) % path.size();
    Polygon segment = segmentRectangle(path[i], path[next], halfThickness);
    if (i == 0) {
      firstSegment = segment;
    }

    std::vector<Polygon> uncovered{segment};
    if (i != 0) {
      subtractFrom(uncovered, previousSegment);
    }
    if (closed && i + 1 == segmentCount && i != 0) {
      subtractFrom(uncovered, firstSegment);
    }
    for (const Polygon& piece : uncovered) {
      appendPolygon(mesh, piece);
    }
    previousSegment = std::move(segment);
  }

  const std::size_t firstJoin = closed ? 0 : 1;
  const std::size_t endJoin = closed ? path.size() : path.size() - 1;
  std::vector<Polygon> firstJoinPieces;
  std::vector<Polygon> previousJoinPieces;
  for (std::size_t i = firstJoin; i < endJoin; ++i) {
    const std::size_t previous = (i + path.size() - 1) % path.size();
    const std::size_t next = (i + 1) % path.size();
    Polygon join = outerJoin(asPoint(path[i]), asPoint(path[previous]),
                             asPoint(path[next]), halfThickness);
    std::vector<Polygon> uncovered;
    if (hasArea(join)) {
      uncovered.push_back(std::move(join));
    }
    if (uncovered.size() == 1 && uncovered.front().size() == 3) {
      subtractFrom(uncovered, segmentRectangle(path[previous], path[i], halfThickness));
      subtractFrom(uncovered, segmentRectangle(path[i], path[next], halfThickness));
    }
    if (i > firstJoin) {
      for (const Polygon& cover : previousJoinPieces) {
        subtractFrom(uncovered, cover);
      }
    }
    if (closed && i + 1 == endJoin && i != firstJoin) {
      for (const Polygon& cover : firstJoinPieces) {
        subtractFrom(uncovered, cover);
      }
    }
    for (const Polygon& piece : uncovered) {
      appendPolygon(mesh, piece);
    }
    if (i == firstJoin) {
      firstJoinPieces = uncovered;
    }
    previousJoinPieces = std::move(uncovered);
  }
  return mesh;
}

}  // namespace wyrm::render2d::detail
