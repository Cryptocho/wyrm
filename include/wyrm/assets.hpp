#pragma once

#include <wyrm/render3d.hpp>

#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

namespace wyrm::assets {

struct AssetStats final {
  std::uint64_t nodeCount = 0;       // Nodes reached from the selected scene.
  std::uint64_t primitiveCount = 0;  // SceneObject draws, including repeated mesh instances.
  std::uint64_t vertexCount = 0;     // Vertex references across draws, including shared mesh instances.
  std::uint64_t triangleCount = 0;   // Triangles across draws, including shared mesh instances.
  std::uint64_t materialCount = 0;   // Unique material handles used by the selected scene.
  std::uint64_t imageCount = 0;      // Unique decoded image-index/color-space pairs used by the scene.
};

// A successfully loaded, immutable CPU-side asset. Each object represents one
// glTF node primitive. Geometry remains primitive-local; object transforms are
// the accumulated node-to-world transforms for the selected glTF scene.
struct Asset final {
  std::filesystem::path source;
  std::string sourceSha256;
  std::vector<render3d::SceneObject> objects;
  AssetStats stats;
};

class AssetLoadError final : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

// Loads the default glTF scene in a binary glTF 2.0 file. All returned meshes,
// materials, and decoded images are shared immutable handles owned by Asset's
// objects; an exception leaves any previously held Asset unchanged.
[[nodiscard]] Asset loadGlb(const std::filesystem::path& path);

}  // namespace wyrm::assets
