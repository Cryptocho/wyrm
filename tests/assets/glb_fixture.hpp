#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace wyrm::test::assets {

#include "jpeg_payload.inc"

enum class FixtureKind {
  Nominal,
  AlphaModes,
  NormalizedShortRotation,
  MissingTexture,
  UnsupportedRequired,
  InvalidIndex,
  OutOfBounds,
  DeclaredShortBuffer,
  MissingUvBaseColor,
  InvalidWeights,
  InvalidSkin,
  InvalidAnimationChannel,
  InstancedParent,
  NestedRequiredExtension,
  NonAffineMatrix,
  HardEdge,
  MirroredUv,
  Empty
};


struct BufferView final {
  std::size_t offset;
  std::size_t length;
  int target;
};
struct Accessor final {
  std::size_t view;
  int componentType;
  std::string type;
  std::size_t count;
  std::string min;
  std::string max;
  bool normalized = false;
};

inline std::uint32_t crc32(const std::uint8_t* data, std::size_t size) {
  std::uint32_t crc = 0xffffffffu;
  for (std::size_t i = 0; i < size; ++i) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1u) ^ (0xedb88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}

inline void appendBigEndian(std::vector<std::uint8_t>& out, std::uint32_t value) {
  out.push_back(static_cast<std::uint8_t>(value >> 24u));
  out.push_back(static_cast<std::uint8_t>(value >> 16u));
  out.push_back(static_cast<std::uint8_t>(value >> 8u));
  out.push_back(static_cast<std::uint8_t>(value));
}

inline void pngChunk(std::vector<std::uint8_t>& png, std::string_view tag, const std::vector<std::uint8_t>& payload) {
  appendBigEndian(png, static_cast<std::uint32_t>(payload.size()));
  const auto start = png.size();
  for (const char c : tag) png.push_back(static_cast<std::uint8_t>(c));
  png.insert(png.end(), payload.begin(), payload.end());
  appendBigEndian(png, crc32(png.data() + start, png.size() - start));
}

inline std::vector<std::uint8_t> tinyPng(const std::array<std::array<std::uint8_t, 4>, 4>& pixels) {
  std::vector<std::uint8_t> png{137, 80, 78, 71, 13, 10, 26, 10};
  std::vector<std::uint8_t> ihdr;
  appendBigEndian(ihdr, 2);
  appendBigEndian(ihdr, 2);
  ihdr.insert(ihdr.end(), {8, 6, 0, 0, 0});
  pngChunk(png, "IHDR", ihdr);

  std::vector<std::uint8_t> raw;
  for (int row = 0; row < 2; ++row) {
    raw.push_back(0);  // PNG filter None.
    for (int col = 0; col < 2; ++col) {
      const auto& color = pixels[static_cast<std::size_t>(row * 2 + col)];
      raw.insert(raw.end(), color.begin(), color.end());
    }
  }
  std::vector<std::uint8_t> zlib{0x78, 0x01};
  std::size_t cursor = 0;
  while (cursor < raw.size()) {
    const std::size_t block = std::min<std::size_t>(65535, raw.size() - cursor);
    zlib.push_back(cursor + block == raw.size() ? 0x01 : 0x00);  // Stored DEFLATE block.
    const auto length = static_cast<std::uint16_t>(block);
    const auto inverse = static_cast<std::uint16_t>(~length);
    zlib.push_back(static_cast<std::uint8_t>(length));
    zlib.push_back(static_cast<std::uint8_t>(length >> 8u));
    zlib.push_back(static_cast<std::uint8_t>(inverse));
    zlib.push_back(static_cast<std::uint8_t>(inverse >> 8u));
    zlib.insert(zlib.end(), raw.begin() + static_cast<std::ptrdiff_t>(cursor),
                raw.begin() + static_cast<std::ptrdiff_t>(cursor + block));
    cursor += block;
  }
  std::uint32_t a = 1, b = 0;
  for (const std::uint8_t byte : raw) {
    a = (a + byte) % 65521u;
    b = (b + a) % 65521u;
  }
  appendBigEndian(zlib, (b << 16u) | a);
  pngChunk(png, "IDAT", zlib);
  pngChunk(png, "IEND", {});
  return png;
}

inline void appendU32(std::vector<std::uint8_t>& out, std::uint32_t value) {
  out.push_back(static_cast<std::uint8_t>(value));
  out.push_back(static_cast<std::uint8_t>(value >> 8u));
  out.push_back(static_cast<std::uint8_t>(value >> 16u));
  out.push_back(static_cast<std::uint8_t>(value >> 24u));
}
inline void appendU16(std::vector<std::uint8_t>& out, std::uint16_t value) {
  out.push_back(static_cast<std::uint8_t>(value));
  out.push_back(static_cast<std::uint8_t>(value >> 8u));
}

template <typename T>
inline void appendRaw(std::vector<std::uint8_t>& out, const std::vector<T>& values) {
  const auto* begin = reinterpret_cast<const std::uint8_t*>(values.data());
  out.insert(out.end(), begin, begin + values.size() * sizeof(T));
}

class GlbBuilder final {
 public:
  std::size_t addView(std::vector<std::uint8_t> data, int target) {
    while (binary_.size() % 4) binary_.push_back(0);
    const std::size_t index = views_.size();
    views_.push_back({binary_.size(), data.size(), target});
    binary_.insert(binary_.end(), data.begin(), data.end());
    return index;
  }

  template <typename T>
  std::size_t addAccessor(const std::vector<T>& values, int componentType, std::string type, std::size_t count,
                          std::string min = {}, std::string max = {}, int target = 34962,
                          bool normalized = false) {
    auto data = std::vector<std::uint8_t>{};
    appendRaw(data, values);
    const auto view = addView(std::move(data), target);
    const auto index = accessors_.size();
    accessors_.push_back({view, componentType, std::move(type), count, std::move(min), std::move(max), normalized});
    return index;
  }

  std::size_t addImage(const std::vector<std::uint8_t>& data) { return addView(data, 0); }

  void write(const std::filesystem::path& path, FixtureKind kind) {
    if (kind == FixtureKind::AlphaModes) {
      writeAlphaModes(path);
      return;
    }
    if (kind == FixtureKind::NormalizedShortRotation) {
      writeNormalizedShortRotation(path);
      return;
    }
    if (kind == FixtureKind::InvalidWeights || kind == FixtureKind::InvalidSkin ||
        kind == FixtureKind::InvalidAnimationChannel) {
      writeSkinErrorFixture(path, kind);
      return;
    }
    if (kind == FixtureKind::HardEdge) {
      writeHardEdge(path);
      return;
    }
    if (kind == FixtureKind::MirroredUv) {
      writeMirroredUv(path);
      return;
    }
    const bool empty = kind == FixtureKind::Empty;
    std::size_t invalidView = 0;
    std::size_t positionAccessor = 0;
    std::size_t indexAccessor = 0;
    if (!empty) {
      const std::array<std::array<std::uint8_t, 4>, 4> albedo{{
          {{255, 20, 10, 255}}, {{10, 255, 30, 255}}, {{20, 40, 255, 255}}, {{255, 230, 10, 255}},
      }};
      const std::array<std::array<std::uint8_t, 4>, 4> mr{{
          {{0, 64, 192, 255}}, {{0, 64, 192, 255}}, {{0, 64, 192, 255}}, {{0, 64, 192, 255}},
      }};
      const std::array<std::array<std::uint8_t, 4>, 4> normal{{
          {{218, 128, 235, 255}}, {{218, 128, 235, 255}}, {{218, 128, 235, 255}}, {{218, 128, 235, 255}},
      }};
      const auto albedoPng = tinyPng(albedo);
      const auto mrPng = tinyPng(mr);
      const auto normalPng = tinyPng(normal);
      const auto jpeg = jpegPayload();

      const std::array<std::array<float, 3>, 4> leftPositions{{
          {{-0.95f, -0.60f, 0.0f}}, {{-0.15f, -0.60f, 0.0f}}, {{-0.15f, 0.60f, 0.0f}}, {{-0.95f, 0.60f, 0.0f}},
      }};
      const std::array<std::array<float, 3>, 4> rightPositions{{
          {{0.15f, -0.60f, 0.0f}}, {{0.95f, -0.60f, 0.0f}}, {{0.95f, 0.60f, 0.0f}}, {{0.15f, 0.60f, 0.0f}},
      }};
      const std::vector<float> texcoords{0, 1, 1, 1, 1, 0, 0, 0};
      const std::vector<float> tangents{1, 0, 0, -1, 1, 0, 0, -1, 1, 0, 0, -1, 1, 0, 0, -1};
      const std::vector<std::uint16_t> goodIndices{0, 1, 2, 0, 2, 3};
      auto badIndices = goodIndices;
      badIndices.back() = 9;
      std::vector<float> firstPosition;
      std::vector<float> secondPosition;
      for (const auto& p : leftPositions) firstPosition.insert(firstPosition.end(), p.begin(), p.end());
      for (const auto& p : rightPositions) secondPosition.insert(secondPosition.end(), p.begin(), p.end());
      positionAccessor = addAccessor(firstPosition, 5126, "VEC3", 4, "[-0.95,-0.6,0]", "[-0.15,0.6,0]");
      const auto normalAccessor = addAccessor(std::vector<float>{0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1}, 5126, "VEC3", 4);
      const auto uvAccessor = addAccessor(texcoords, 5126, "VEC2", 4);
      const auto tangentAccessor = addAccessor(tangents, 5126, "VEC4", 4);
      indexAccessor = addAccessor(kind == FixtureKind::InvalidIndex ? badIndices : goodIndices, 5123, "SCALAR", 6, {}, {}, 34963);
      const auto secondPositionAccessor = addAccessor(secondPosition, 5126, "VEC3", 4, "[0.15,-0.6,0]", "[0.95,0.6,0]");
      const auto secondNormalAccessor = addAccessor(std::vector<float>{0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1}, 5126, "VEC3", 4);
      const auto secondUvAccessor = addAccessor(texcoords, 5126, "VEC2", 4);
      const auto secondIndexAccessor = addAccessor(goodIndices, 5123, "SCALAR", 6, {}, {}, 34963);
      invalidView = views_[accessors_[positionAccessor].view].length ? accessors_[positionAccessor].view : 0;
      const auto image0 = addImage(albedoPng);
      const auto image1 = addImage(mrPng);
      const auto image2 = addImage(normalPng);
      const auto image3 = addImage(jpeg);
      imageViews_ = {image0, image1, image2, image3};
      extraAccessors_ = {normalAccessor, uvAccessor, tangentAccessor, secondPositionAccessor, secondNormalAccessor,
                         secondUvAccessor, secondIndexAccessor};
      if (kind == FixtureKind::OutOfBounds) views_[invalidView].length -= 4;
    }

    std::ostringstream json;
    json << R"({"asset":{"version":"2.0","generator":"wyrm-asset-test"},)";
    if (kind == FixtureKind::UnsupportedRequired) {
      json << R"("extensionsRequired":["EXT_wyrm_test_required"],)";
    }
    if (!empty) {
      json << R"("buffers":[{"byteLength":)" << (kind == FixtureKind::DeclaredShortBuffer ? 4 : binary_.size())
           << R"(}],"bufferViews":[)";
      for (std::size_t i = 0; i < views_.size(); ++i) {
        if (i) json << ',';
        const auto& view = views_[i];
        json << R"({"buffer":0,"byteOffset":)" << view.offset << R"(,"byteLength":)" << view.length;
        if (view.target) json << R"(,"target":)" << view.target;
        json << '}';
      }
      json << R"(],"accessors":[)";
      for (std::size_t i = 0; i < accessors_.size(); ++i) {
        if (i) json << ',';
        const auto& accessor = accessors_[i];
        json << R"({"bufferView":)" << accessor.view << R"(,"componentType":)" << accessor.componentType
             << R"(,"count":)" << accessor.count << R"(,"type":")" << accessor.type << '"';
        if (!accessor.min.empty()) json << R"(,"min":)" << accessor.min;
        if (!accessor.max.empty()) json << R"(,"max":)" << accessor.max;
        json << '}';
      }
      json << R"(],"images":[)";
      if (kind == FixtureKind::MissingTexture) {
        json << R"({"uri":"missing-image-not-present.png"},)";
      } else {
        json << R"({"bufferView":)" << imageViews_[0] << R"(,"mimeType":"image/png"},)";
      }
      json << R"({"bufferView":)" << imageViews_[1] << R"(,"mimeType":"image/png"},)"
           << R"({"bufferView":)" << imageViews_[2] << R"(,"mimeType":"image/png"},)"
           << R"({"bufferView":)" << imageViews_[3] << R"(,"mimeType":"image/jpeg"}],"textures":[)"
           << R"({"source":0},{"source":1},{"source":2},{"source":3}],"materials":[)"
           << R"({"name":"png-tbn","pbrMetallicRoughness":{"baseColorFactor":[0.9,0.8,0.7,1],"metallicFactor":0.8,"roughnessFactor":0.6,"baseColorTexture":{"index":0},"metallicRoughnessTexture":{"index":1}},"normalTexture":{"index":2,"scale":0.5},"occlusionTexture":{"index":0},"emissiveFactor":[1,1,1],"emissiveTexture":{"index":0}},)"
           << R"({"name":"jpeg-derived-tbn","pbrMetallicRoughness":{"baseColorFactor":[0.8,0.9,0.7,1],"metallicFactor":0.4,"roughnessFactor":0.75,"baseColorTexture":{"index":3},"metallicRoughnessTexture":{"index":1}},"normalTexture":{"index":2,"scale":1},"emissiveFactor":[1,1,1],"emissiveTexture":{"index":3}}],)"
           << R"("meshes":[{"name":"two-finish-mesh","primitives":[)"
           << R"({"attributes":{"POSITION":)" << positionAccessor << R"(,"NORMAL":)" << extraAccessors_[0]
           << R"(,"TEXCOORD_0":)" << extraAccessors_[1] << R"(,"TANGENT":)" << extraAccessors_[2]
           << R"(},"indices":)" << indexAccessor << R"(,"material":0},)"
           << R"({"attributes":{"POSITION":)" << extraAccessors_[3] << R"(,"NORMAL":)" << extraAccessors_[4]
           << R"(,"TEXCOORD_0":)" << extraAccessors_[5] << R"(},"indices":)" << extraAccessors_[6]
           << R"(,"material":1}]}],"nodes":[{"name":"mirrored-child","mesh":0,"translation":[)"
           << 0.2f
           << R"(,-0.1,-3],"scale":[-1.25,0.75,1]}],"scenes":[{"nodes":[0]}],"scene":0)";
    } else {
      json << R"("scenes":[{"nodes":[]}],"scene":0)";
    }
    std::string jsonText = json.str();
    if (kind == FixtureKind::MissingUvBaseColor) {
      replaceOnce(jsonText, R"(,"TEXCOORD_0":2)", "");
      replaceOnce(jsonText, R"("normalTexture":{"index":2,"scale":0.5},)", "");
    }
    if (kind == FixtureKind::InstancedParent) {
      replaceArray(jsonText, R"("nodes":[)", R"(],"scenes":[)",
                   R"({"name":"instance-parent","translation":[0.2,-0.1,-3],"scale":[-1.25,0.75,1],"children":[1,2,3]},)"
                   R"({"name":"first-instance","mesh":0},{"name":"second-instance","mesh":0,"translation":[0.8,0,0]},)"
                   R"({"name":"cable_out","translation":[0.5,0.25,0]})");
    }
    if (kind == FixtureKind::NonAffineMatrix) {
      replaceOnce(jsonText, R"("translation":[0.2,-0.1,-3],"scale":[-1.25,0.75,1])",
                  R"("matrix":[1,0,0,0.5,0,1,0,0,0,0,1,0,0,0,-3,1])");
    }
    if (kind == FixtureKind::NestedRequiredExtension) {
      const auto assetEnd = jsonText.find("},");
      if (assetEnd == std::string::npos) throw std::runtime_error("fixture root asset object is malformed");
      jsonText.insert(assetEnd + 2, R"("extras":{"extensionsRequired":["EXT_wyrm_nested_test"]},)");
    }
    jsonText.push_back('}');
    writeGlbChunks(path, std::move(jsonText), empty ? std::vector<std::uint8_t>{} : binary_, !empty);
  }

 private:
  static std::vector<std::uint8_t> jpegPayload() {
    return std::vector<std::uint8_t>(kFixtureJpeg.begin(), kFixtureJpeg.end());
  }
  static void replaceOnce(std::string& text, std::string_view from, std::string_view to) {
    const auto position = text.find(from);
    if (position == std::string::npos) throw std::runtime_error("fixture mutation token not found");
    text.replace(position, from.size(), to);
  }

  static void replaceArray(std::string& text, std::string_view opening, std::string_view closing,
                           std::string_view contents) {
    const auto start = text.find(opening);
    if (start == std::string::npos) throw std::runtime_error("fixture array opener not found");
    const auto begin = start + opening.size();
    const auto end = text.find(closing, begin);
    if (end == std::string::npos) throw std::runtime_error("fixture array closer not found");
    text.replace(begin, end - begin, contents);
  }

  static void emitBufferData(std::ostringstream& json, std::size_t byteLength,
                             const std::vector<BufferView>& views, const std::vector<Accessor>& accessors) {
    json << R"("buffers":[{"byteLength":)" << byteLength << R"(}],"bufferViews":[)";
    for (std::size_t i = 0; i < views.size(); ++i) {
      if (i) json << ',';
      const auto& view = views[i];
      json << R"({"buffer":0,"byteOffset":)" << view.offset << R"(,"byteLength":)" << view.length;
      if (view.target) json << R"(,"target":)" << view.target;
      json << '}';
    }
    json << R"(],"accessors":[)";
    for (std::size_t i = 0; i < accessors.size(); ++i) {
      if (i) json << ',';
      const auto& accessor = accessors[i];
      json << R"({"bufferView":)" << accessor.view << R"(,"componentType":)" << accessor.componentType
           << R"(,"count":)" << accessor.count << R"(,"type":")" << accessor.type << '"';
      if (accessor.normalized) json << R"(,"normalized":true)";
      if (!accessor.min.empty()) json << R"(,"min":)" << accessor.min;
      if (!accessor.max.empty()) json << R"(,"max":)" << accessor.max;
      json << '}';
    }
    json << "],";
  }

  void writeAlphaModes(const std::filesystem::path& path) {
    const std::vector<float> positions{-0.35f, -0.35f, 0, 0.35f, -0.35f, 0, 0, 0.35f, 0};
    const std::vector<std::uint16_t> indices{0, 1, 2};
    const auto position = addAccessor(positions, 5126, "VEC3", 3, "[-0.35,-0.35,0]", "[0.35,0.35,0]");
    const auto index = addAccessor(indices, 5123, "SCALAR", 3, {}, {}, 34963);
    std::ostringstream json;
    json << R"({"asset":{"version":"2.0","generator":"wyrm-alpha-mode-test"},)";
    emitBufferData(json, binary_.size(), views_, accessors_);
    json << R"("materials":[)"
         << R"({"pbrMetallicRoughness":{"baseColorFactor":[1,0,0,0.1]},"emissiveFactor":[1,0,0],"alphaMode":"OPAQUE"},)"
         << R"({"pbrMetallicRoughness":{"baseColorFactor":[0,1,0,0]},"emissiveFactor":[0,1,0],"alphaMode":"MASK","alphaCutoff":0.5},)"
         << R"({"pbrMetallicRoughness":{"baseColorFactor":[0,0,1,0.5]},"emissiveFactor":[0,0,1],"alphaMode":"BLEND"},)"
         << R"({"pbrMetallicRoughness":{"baseColorFactor":[1,1,1,1]},"emissiveFactor":[1,1,1]}],"meshes":[)";
    for (std::uint32_t material = 0; material < 4; ++material) {
      if (material) json << ',';
      json << R"({"primitives":[{"attributes":{"POSITION":)" << position << R"(},"indices":)" << index
           << R"(,"material":)" << material << R"(}]})";
    }
    json << R"(],"nodes":[)"
         << R"({"name":"opaque","mesh":0,"translation":[-1,0,-3]},)"
         << R"({"name":"mask","mesh":1,"translation":[0,0,-3]},)"
         << R"({"name":"blend-receiver","mesh":3,"translation":[1.5,0,-3]},)"
         << R"({"name":"blend","mesh":2,"translation":[1,0,-2]}],)"
         << R"("scenes":[{"nodes":[0,1,2,3]}],"scene":0})";
    writeGlbChunks(path, json.str(), binary_, true);
  }

  void writeNormalizedShortRotation(const std::filesystem::path& path) {
    const auto input = addAccessor(std::vector<float>{0.0f, 1.0f}, 5126, "SCALAR", 2, {}, {}, 0);
    const auto output = addAccessor(std::vector<std::int16_t>{0, 0, 0, 32767,
                                                               0, 0, 23170, 23170},
                                   5122, "VEC4", 2, {}, {}, 0, true);
    std::ostringstream json;
    json << R"({"asset":{"version":"2.0","generator":"wyrm-normalized-short-rotation-test"},)";
    emitBufferData(json, binary_.size(), views_, accessors_);
    json << R"("animations":[{"name":"normalized-short-rotation","samplers":[{"input":)"
         << input << R"(,"output":)" << output
         << R"(,"interpolation":"LINEAR"}],"channels":[{"sampler":0,"target":{"node":0,"path":"rotation"}}]}],)"
         << R"("nodes":[{"name":"rotating-node"}],"scenes":[{"nodes":[0]}],"scene":0})";
    writeGlbChunks(path, json.str(), binary_, true);
  }

  void writeSkinErrorFixture(const std::filesystem::path& path, FixtureKind kind) {
    const std::vector<float> positions{-0.4f, -0.4f, 0, 0.4f, -0.4f, 0, 0, 0.4f, 0};
    const std::vector<std::uint16_t> indices{0, 1, 2};
    const std::vector<std::uint8_t> joints(12, 0);
    const float invalidWeight = std::numeric_limits<float>::quiet_NaN();
    const std::vector<float> weights{
        kind == FixtureKind::InvalidWeights ? invalidWeight : 1.0f, 0, 0, 0,
        1.0f, 0, 0, 0,
        1.0f, 0, 0, 0,
    };
    const auto position = addAccessor(positions, 5126, "VEC3", 3);
    const auto joint = addAccessor(joints, 5121, "VEC4", 3);
    const auto weight = addAccessor(weights, 5126, "VEC4", 3);
    const auto index = addAccessor(indices, 5123, "SCALAR", 3, {}, {}, 34963);
    std::size_t input = 0;
    std::size_t output = 0;
    if (kind == FixtureKind::InvalidAnimationChannel) {
      input = addAccessor(std::vector<float>{0, 1}, 5126, "SCALAR", 2);
      output = addAccessor(std::vector<float>{0, 0, 0, 1, 0, 0}, 5126, "VEC3", 2);
    }

    std::ostringstream json;
    json << R"({"asset":{"version":"2.0","generator":"wyrm-invalid-skin-test"},)";
    emitBufferData(json, binary_.size(), views_, accessors_);
    json << R"("meshes":[{"primitives":[{"attributes":{"POSITION":)" << position
         << R"(,"JOINTS_0":)" << joint << R"(,"WEIGHTS_0":)" << weight << R"(},"indices":)"
         << index << R"(}]}],"nodes":[{"name":"skinned-mesh","mesh":0,"skin":0},{"name":"joint"}],)"
         << R"("skins":[{"joints":[)" << (kind == FixtureKind::InvalidSkin ? 99 : 1) << R"(]}],)";
    if (kind == FixtureKind::InvalidAnimationChannel) {
      json << R"("animations":[{"samplers":[{"input":)" << input << R"(,"output":)" << output
           << R"(,"interpolation":"LINEAR"}],"channels":[{"sampler":0,"target":{"node":99,"path":"translation"}}]}],)";
    }
    json << R"("scenes":[{"nodes":[0,1]}],"scene":0})";
    writeGlbChunks(path, json.str(), binary_, true);
  }

  void writeHardEdge(const std::filesystem::path& path) {
    const std::vector<float> positions{0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1};
    const std::vector<std::uint16_t> indices{0, 1, 2, 0, 3, 1};
    const auto position = addAccessor(positions, 5126, "VEC3", 4, "[0,0,0]", "[1,1,1]");
    const auto index = addAccessor(indices, 5123, "SCALAR", 6, {}, {}, 34963);
    std::ostringstream json;
    json << R"({"asset":{"version":"2.0","generator":"wyrm-asset-test-hard-edge"},)";
    emitBufferData(json, binary_.size(), views_, accessors_);
    json << R"("meshes":[{"name":"hard-edge","primitives":[{"attributes":{"POSITION":)"
         << position << R"(},"indices":)" << index
         << R"(}]}],"nodes":[{"name":"hard-edge-node","mesh":0,"translation":[-0.5,-0.5,-3]}],"scenes":[{"nodes":[0]}],"scene":0})";
    writeGlbChunks(path, json.str(), binary_, true);
  }

  void writeMirroredUv(const std::filesystem::path& path) {
    const std::vector<float> positions{-0.75f, -0.6f, 0, 0.75f, -0.6f, 0, 0.75f, 0.6f, 0, -0.75f, 0.6f, 0};
    const std::vector<float> normals{0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1};
    const std::vector<float> texcoords{0, 0, 1, 0, 1, 1, 0, -1};
    const std::vector<std::uint16_t> indices{0, 1, 2, 0, 2, 3};
    const auto position = addAccessor(positions, 5126, "VEC3", 4, "[-0.75,-0.6,0]", "[0.75,0.6,0]");
    const auto normal = addAccessor(normals, 5126, "VEC3", 4);
    const auto uv = addAccessor(texcoords, 5126, "VEC2", 4);
    const auto index = addAccessor(indices, 5123, "SCALAR", 6, {}, {}, 34963);
    const std::array<std::array<std::uint8_t, 4>, 4> normalPixels{{
        {{218, 128, 235, 255}}, {{218, 128, 235, 255}}, {{218, 128, 235, 255}}, {{218, 128, 235, 255}},
    }};
    const auto normalImage = addImage(tinyPng(normalPixels));
    std::ostringstream json;
    json << R"({"asset":{"version":"2.0","generator":"wyrm-asset-test-mirrored-uv"},)";
    emitBufferData(json, binary_.size(), views_, accessors_);
    json << R"("images":[{"bufferView":)" << normalImage << R"(,"mimeType":"image/png"}],)"
         << R"("textures":[{"source":0}],"materials":[{"pbrMetallicRoughness":{"baseColorFactor":[1,1,1,1],"metallicFactor":0,"roughnessFactor":1},"normalTexture":{"index":0,"scale":1}}],)"
         << R"("meshes":[{"name":"mirrored-uv-seam","primitives":[{"attributes":{"POSITION":)"
         << position << R"(,"NORMAL":)" << normal << R"(,"TEXCOORD_0":)" << uv
         << R"(},"indices":)" << index << R"(,"material":0}]}],)"
         << R"("nodes":[{"name":"mirrored-uv-node","mesh":0,"translation":[0,0,-3],"scale":[-1,1,1]}],"scenes":[{"nodes":[0]}],"scene":0})";
    writeGlbChunks(path, json.str(), binary_, true);
  }


  static void writeGlbChunks(const std::filesystem::path& path, std::string json,
                             std::vector<std::uint8_t> binary, bool includeBinary) {
    while (json.size() % 4) json.push_back(' ');
    while (binary.size() % 4) binary.push_back(0);
    const std::size_t length = 12 + 8 + json.size() + (includeBinary ? 8 + binary.size() : 0);
    std::ofstream out(path, std::ios::binary);
    if (!out) throw std::runtime_error("cannot create fixture: " + path.string());
    const auto u32 = [&](std::uint32_t value) {
      const char bytes[4]{static_cast<char>(value), static_cast<char>(value >> 8u),
                          static_cast<char>(value >> 16u), static_cast<char>(value >> 24u)};
      out.write(bytes, sizeof(bytes));
    };
    u32(0x46546c67u);
    u32(2);
    u32(static_cast<std::uint32_t>(length));
    u32(static_cast<std::uint32_t>(json.size()));
    u32(0x4e4f534au);
    out.write(json.data(), static_cast<std::streamsize>(json.size()));
    if (includeBinary) {
      u32(static_cast<std::uint32_t>(binary.size()));
      u32(0x004e4942u);
      out.write(reinterpret_cast<const char*>(binary.data()), static_cast<std::streamsize>(binary.size()));
    }
    if (!out) throw std::runtime_error("failed writing fixture: " + path.string());
  }

  std::vector<std::uint8_t> binary_;
  std::vector<BufferView> views_;
  std::vector<Accessor> accessors_;
  std::vector<std::size_t> imageViews_;
  std::vector<std::size_t> extraAccessors_;
};

}  // namespace wyrm::test::assets
