#include "render2d/geometry.hpp"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <numbers>
#include <span>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace {

using wyrm::render2d::Rect;
using wyrm::render2d::detail::Triangle;
using wyrm::render2d::detail::TriangleMesh;

void fail(std::string_view message) {
  std::cerr << message << '\n';
  std::exit(1);
}

void require(bool condition, std::string_view message) {
  if (!condition) {
    fail(message);
  }
}

void requireNear(double actual, double expected, double tolerance, std::string_view message) {
  if (!std::isfinite(actual) || std::abs(actual - expected) > tolerance) {
    fail(message);
  }
}

double triangleArea(const Triangle& triangle) {
  const double abx = static_cast<double>(triangle.b.x) - triangle.a.x;
  const double aby = static_cast<double>(triangle.b.y) - triangle.a.y;
  const double acx = static_cast<double>(triangle.c.x) - triangle.a.x;
  const double acy = static_cast<double>(triangle.c.y) - triangle.a.y;
  return std::abs(abx * acy - aby * acx) * 0.5;
}

double meshArea(const TriangleMesh& mesh) {
  double total = 0.0;
  for (const Triangle& triangle : mesh) {
    total += triangleArea(triangle);
  }
  return total;
}

bool containsStrict(const Triangle& triangle, glm::vec2 point) {
  const auto side = [point](glm::vec2 from, glm::vec2 to) {
    return (static_cast<double>(to.x) - from.x) * (static_cast<double>(point.y) - from.y) -
           (static_cast<double>(to.y) - from.y) * (static_cast<double>(point.x) - from.x);
  };
  const double ab = side(triangle.a, triangle.b);
  const double bc = side(triangle.b, triangle.c);
  const double ca = side(triangle.c, triangle.a);
  constexpr double epsilon = 1.0e-8;
  return (ab > epsilon && bc > epsilon && ca > epsilon) ||
         (ab < -epsilon && bc < -epsilon && ca < -epsilon);
}

std::size_t triangleCoverage(const TriangleMesh& mesh, glm::vec2 point) {
  std::size_t coveringTriangles = 0;
  for (const Triangle& triangle : mesh) {
    coveringTriangles += containsStrict(triangle, point) ? 1U : 0U;
  }
  return coveringTriangles;
}

void requireFiniteMesh(const TriangleMesh& mesh) {
  for (const Triangle& triangle : mesh) {
    for (const glm::vec2 point : {triangle.a, triangle.b, triangle.c}) {
      require(std::isfinite(point.x) && std::isfinite(point.y), "tessellator returned a non-finite vertex");
    }
  }
}

template <typename Function>
void requireThrows(Function&& function, std::string_view message) {
  try {
    function();
  } catch (const std::exception&) {
    return;
  }
  fail(message);
}

void testLocalTransformStack() {
  using wyrm::render2d::detail::LocalTransform;
  LocalTransform transform;
  const glm::vec2 identityPoint = transform.apply({3.0f, -4.0f});
  requireNear(identityPoint.x, 3.0, 1.0e-6, "local transform must start at identity");
  requireNear(identityPoint.y, -4.0, 1.0e-6, "local transform must start at identity");

  constexpr float halfPi = 1.57079632679489661923f;
  transform.push({10.0f, 0.0f}, halfPi, {2.0f, 3.0f});
  glm::vec2 point = transform.apply({1.0f, 0.0f});
  requireNear(point.x, 10.0, 1.0e-5, "translation/rotation/scale order must be T*R*S");
  requireNear(point.y, 2.0, 1.0e-5, "translation/rotation/scale order must be T*R*S");

  transform.push({1.0f, 0.0f}, 0.0f, {1.0f, 1.0f});
  point = transform.apply({1.0f, 0.0f});
  requireNear(point.x, 10.0, 1.0e-5, "nested transforms must compose under their parent");
  requireNear(point.y, 4.0, 1.0e-5, "nested transforms must compose under their parent");
  transform.pop();
  point = transform.apply({1.0f, 0.0f});
  requireNear(point.y, 2.0, 1.0e-5, "popping a nested transform must restore its parent");
  transform.pop();
  point = transform.apply({1.0f, 0.0f});
  requireNear(point.x, 1.0, 1.0e-6, "popping the outer transform must restore identity");
  requireNear(point.y, 0.0, 1.0e-6, "popping the outer transform must restore identity");
  requireThrows([&transform] { transform.pop(); }, "popping the identity transform must fail");

  transform.push({2.0f, 3.0f}, 0.0f, {1.0f, 1.0f});
  transform.reset();
  point = transform.apply({2.0f, 3.0f});
  requireNear(point.x, 2.0, 1.0e-6, "reset must discard all local transforms");
  requireNear(point.y, 3.0, 1.0e-6, "reset must discard all local transforms");
  requireThrows(
      [&transform] {
        transform.push({0.0f, 0.0f}, 0.0f, {std::numeric_limits<float>::infinity(), 1.0f});
      },
      "non-finite local transforms must be rejected");
}

void testFilledShapesAndOutlines() {
  using namespace wyrm::render2d::detail;
  const TriangleMesh rectangleOutline = tessellateRoundedRectOutline({0.0f, 0.0f, 10.0f, 6.0f},
                                                                      0.0f, 1.0f, 4);
  requireNear(meshArea(rectangleOutline), 28.0, 1.0e-5,
              "rectangular outline should cover one-pixel border without overlap");

  const TriangleMesh rounded = tessellateRoundedRect({0.0f, 0.0f, 10.0f, 6.0f}, 1.0f, 8);
  require(!rounded.empty(), "rounded rectangle should produce triangles");
  require(meshArea(rounded) > 50.0 && meshArea(rounded) < 60.0,
          "rounded rectangle should approximate its filled area");

  const TriangleMesh ellipse = tessellateEllipse({0.0f, 0.0f}, {2.0f, 1.0f}, 64);
  requireNear(meshArea(ellipse), std::numbers::pi_v<double> * 2.0, 0.02,
              "ellipse should approximate its expected area");
  const TriangleMesh ellipseOutline =
      tessellateEllipseOutline({0.0f, 0.0f}, {2.0f, 1.0f}, 0.1f, 64);
  require(!ellipseOutline.empty() && meshArea(ellipseOutline) < meshArea(ellipse),
          "ellipse outline should form an inset ring");

  const std::vector<glm::vec2> square{{0.0f, 0.0f}, {10.0f, 0.0f},
                                      {10.0f, 10.0f}, {0.0f, 10.0f}};
  const TriangleMesh polygon = tessellatePolygon(square);
  const TriangleMesh polygonOutline = tessellatePolygonOutline(square, 1.0f);
  requireNear(meshArea(polygon), 100.0, 1.0e-6, "convex polygon fill area must be preserved");
  requireNear(meshArea(polygonOutline), 36.0, 1.0e-5,
              "convex polygon outline should be a non-overlapping inset ring");
  const TriangleMesh collapsedOutline = tessellatePolygonOutline(square, 6.0f);
  requireNear(meshArea(collapsedOutline), 100.0, 1.0e-5,
              "a collapsed thick outline should become a single filled polygon");

  const std::vector<glm::vec2> concave{{0.0f, 0.0f}, {10.0f, 0.0f}, {5.0f, 4.0f},
                                       {10.0f, 10.0f}, {0.0f, 10.0f}};
  requireThrows([&concave] { (void)tessellatePolygon(concave); },
                "concave polygons must be rejected by the convex tessellator");

  const TriangleMesh fullOutline = tessellateRoundedRectOutline({0.0f, 0.0f, 4.0f, 4.0f},
                                                                 2.0f, 3.0f, 4);
  require(!fullOutline.empty(), "outline thicker than its shape should become a filled shape");
  requireFiniteMesh(rectangleOutline);
  requireFiniteMesh(rounded);
  requireFiniteMesh(ellipse);
  requireFiniteMesh(ellipseOutline);
  requireFiniteMesh(polygonOutline);
  requireFiniteMesh(collapsedOutline);
  requireFiniteMesh(fullOutline);
}

void testArcsAndSectors() {
  using namespace wyrm::render2d::detail;
  constexpr float quarterTurn = 1.57079632679489661923f;
  constexpr float fullTurn = 2.0f * std::numbers::pi_v<float>;
  const TriangleMesh sector = tessellateSector({0.0f, 0.0f}, 2.0f, 0.0f, quarterTurn, 32);
  requireNear(meshArea(sector), std::numbers::pi_v<double>, 0.02,
              "quarter sector should approximate one quarter of a circle");
  const TriangleMesh arc = tessellateArc({0.0f, 0.0f}, 2.0f, 0.0f, quarterTurn, 0.5f, 16);
  require(!arc.empty(), "arc should produce a stroked path");
  const TriangleMesh fullSector = tessellateSector({0.0f, 0.0f}, 2.0f, 0.0f, fullTurn, 32);
  const TriangleMesh fullArc = tessellateArc({0.0f, 0.0f}, 2.0f, 0.0f, fullTurn, 0.5f, 32);
  requireNear(meshArea(fullSector), std::numbers::pi_v<double> * 4.0, 0.1,
              "a float 2pi sweep should make a complete sector");
  require(!fullArc.empty(), "a float 2pi sweep should make a complete arc");
  require(tessellateArc({0.0f, 0.0f}, 2.0f, 0.0f, 0.0f, 1.0f, 16).empty(),
          "zero-sweep arc should have no geometry");
  require(tessellateSector({0.0f, 0.0f}, 2.0f, 0.0f, 0.0f, 16).empty(),
          "zero-sweep sector should have no geometry");
  requireThrows(
      [] {
        (void)tessellateSector({0.0f, 0.0f}, 2.0f, 0.0f,
                               1.5f * std::numbers::pi_v<float>, 1);
      },
      "a 270-degree sector must not use a single triangle segment");
  requireThrows(
      [] {
        (void)tessellateArc({0.0f, 0.0f}, 2.0f, 0.0f,
                            1.5f * std::numbers::pi_v<float>, 0.5f, 1);
      },
      "a 270-degree arc must not collapse to one straight segment");
  require(!tessellateSector({0.0f, 0.0f}, 2.0f, 0.0f,
                            1.5f * std::numbers::pi_v<float>, 2).empty(),
          "a large sector sweep should work with enough subdivisions");
  requireThrows(
      [] { (void)tessellateSector({0.0f, 0.0f}, 2.0f, 0.0f, 7.0f, 16); },
      "sector sweep beyond one turn must be rejected");
  requireThrows(
      [fullTurn] {
        (void)tessellateArc({0.0f, 0.0f}, 2.0f, 0.0f, fullTurn + 0.01f, 0.5f, 32);
      },
      "arc sweep beyond one turn must be rejected");
  requireFiniteMesh(arc);
  requireFiniteMesh(sector);
  requireFiniteMesh(fullArc);
}

void testPolylineJoinsAndDegeneratePaths() {
  using wyrm::render2d::detail::tessellatePolyline;
  const std::vector<glm::vec2> corner{{0.0f, 0.0f}, {10.0f, 0.0f}, {10.0f, 10.0f}};
  const TriangleMesh joined = tessellatePolyline(corner, 2.0f);
  requireNear(meshArea(joined), 40.0, 1.0e-5,
              "joined stroke should include its full bounded outer miter without overlap");
  require(triangleCoverage(joined, {10.5f, -0.75f}) == 1 &&
              triangleCoverage(joined, {10.75f, -0.25f}) == 1,
          "both halves of a left-turn outer join must cover beyond both segment rectangles");

  for (float y = -0.95f; y <= 10.95f; y += 0.2f) {
    for (float x = -0.95f; x <= 10.95f; x += 0.2f) {
      require(triangleCoverage(joined, {x, y}) <= 1,
              "ordinary polyline corner must not draw translucent pixels more than once");
    }
  }

  const std::vector<glm::vec2> rightCorner{{0.0f, 0.0f}, {10.0f, 0.0f}, {10.0f, -10.0f}};
  const TriangleMesh rightJoined = tessellatePolyline(rightCorner, 2.0f);
  requireNear(meshArea(rightJoined), 40.0, 1.0e-5,
              "right-turn join should include its bounded outer miter");
  require(triangleCoverage(rightJoined, {10.5f, 0.75f}) == 1 &&
              triangleCoverage(rightJoined, {10.75f, 0.1f}) == 1,
          "both halves of a right-turn outer join must cover beyond both segment rectangles");

  const std::vector<glm::vec2> withDuplicates{{0.0f, 0.0f}, {0.0f, 0.0f},
                                               {10.0f, 0.0f}, {10.0f, 0.0f}};
  const TriangleMesh straight = tessellatePolyline(withDuplicates, 2.0f);
  require(straight.size() == 2, "consecutive duplicate points should be ignored");
  requireNear(meshArea(straight), 20.0, 1.0e-5, "duplicate points must not change a simple stroke");
  require(tessellatePolyline(std::span<const glm::vec2>{}, 1.0f).empty(),
          "empty polyline should have no geometry");
  const std::vector<glm::vec2> onePoint{{1.0f, 2.0f}};
  require(tessellatePolyline(onePoint, 1.0f).empty(), "one-point polyline should have no stroke");
  const std::vector<glm::vec2> repeatedPoint{{1.0f, 2.0f}, {1.0f, 2.0f}, {1.0f, 2.0f}};
  require(tessellatePolyline(repeatedPoint, 1.0f).empty(),
          "all-duplicate polyline should have no stroke");
  const std::vector<glm::vec2> retraced{{0.0f, 0.0f}, {10.0f, 0.0f}, {0.0f, 0.0f}};
  const TriangleMesh retracedLine = tessellatePolyline(retraced, 2.0f);
  requireNear(meshArea(retracedLine), 20.0, 1.0e-5,
              "an A-B-A path should draw the two-point stroke once");
  const std::vector<glm::vec2> shortCorner{{0.0f, 0.0f}, {5.0f, 0.0f}, {5.0f, 100.0f}};
  const TriangleMesh shortJoined = tessellatePolyline(shortCorner, 20.0f);
  requireNear(meshArea(shortJoined), 2150.0, 1.0e-4,
              "a short segment at a thick right-angle join should include the outer miter area");
  require(triangleCoverage(shortJoined, {-2.5f, 9.0f}) == 1,
          "a short-segment right-angle join must not have overlapping triangle interiors");
  require(triangleCoverage(shortJoined, {12.0f, -5.0f}) == 1,
          "a short-segment outer join should cover beyond both segment rectangles");

  const std::vector<glm::vec2> nearReversal{{0.0f, 0.0f}, {10.0f, 0.0f}, {0.1f, 0.1f}};
  const TriangleMesh reversed = tessellatePolyline(nearReversal, 2.0f);
  for (const Triangle& triangle : reversed) {
    for (const glm::vec2 point : {triangle.a, triangle.b, triangle.c}) {
      require(std::abs(point.x) < 20.0f && std::abs(point.y) < 2.0f,
              "a near-reversal join must not create a long miter spike");
    }
  }

  const std::vector<glm::vec2> closed{{0.0f, 0.0f}, {10.0f, 0.0f}, {5.0f, 10.0f}, {0.0f, 0.0f}};
  const TriangleMesh closedMesh = tessellatePolyline(closed, 1.0f);
  require(!closedMesh.empty(),
          "a polyline explicitly returning to its start should use continuous closed joins");
  require(triangleCoverage(closedMesh, {-0.5f, 0.1f}) == 1,
          "the closing join must cover its outer corner exactly once");
  for (float y = -0.45f; y <= 10.45f; y += 0.2f) {
    for (float x = -0.45f; x <= 10.45f; x += 0.2f) {
      require(triangleCoverage(closedMesh, {x, y}) <= 1,
              "closed polyline joins must not draw translucent pixels more than once");
    }
  }
  requireFiniteMesh(joined);
  requireFiniteMesh(rightJoined);
  requireFiniteMesh(straight);
  requireFiniteMesh(retracedLine);
  requireFiniteMesh(shortJoined);
  requireFiniteMesh(reversed);
  requireFiniteMesh(closedMesh);
}

}  // namespace

int main() {
  testLocalTransformStack();
  testFilledShapesAndOutlines();
  testArcsAndSectors();
  testPolylineJoinsAndDegeneratePaths();
  return 0;
}
