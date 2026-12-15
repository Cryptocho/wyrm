#include <wyrm/assets.hpp>

#include <fastgltf/parser.hpp>
#include <fastgltf/tools.hpp>
#include <stb_image.h>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <bit>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <sstream>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace wyrm::assets {
namespace {

using ByteSpan = std::span<const std::byte>;
constexpr std::uint32_t kGlbMagic = 0x46546C67u;
constexpr std::uint32_t kJsonChunk = 0x4E4F534Au;
constexpr std::uint32_t kMaxResourceIndex = std::numeric_limits<std::uint32_t>::max();

[[noreturn]] void fail(const std::filesystem::path& path, std::string_view stage,
                       std::string message, std::string_view node = {}) {
  std::ostringstream out;
  out << path.generic_string() << ": " << stage;
  if (!node.empty()) out << " (node " << node << ')';
  out << ": " << message;
  throw AssetLoadError(out.str());
}

std::string nodeLabel(const fastgltf::Node& node, std::size_t index) {
  if (!node.name.empty()) return node.name;
  return "node[" + std::to_string(index) + "]";
}

std::uint32_t readU32LE(ByteSpan bytes, std::size_t offset) {
  if (offset > bytes.size() || bytes.size() - offset < 4) return 0;
  return std::uint32_t(std::to_integer<std::uint8_t>(bytes[offset])) |
         (std::uint32_t(std::to_integer<std::uint8_t>(bytes[offset + 1])) << 8u) |
         (std::uint32_t(std::to_integer<std::uint8_t>(bytes[offset + 2])) << 16u) |
         (std::uint32_t(std::to_integer<std::uint8_t>(bytes[offset + 3])) << 24u);
}

std::vector<std::byte> readFile(const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary | std::ios::ate);
  if (!input) fail(path, "open", "could not open GLB file");
  const auto end = input.tellg();
  if (end < 0) fail(path, "read", "could not determine GLB file size");
  const auto unsignedSize = static_cast<std::uintmax_t>(end);
  if (unsignedSize < 20) fail(path, "read", "file is too small to be a GLB 2.0 container");
  if (unsignedSize > std::numeric_limits<std::uint32_t>::max()) {
    fail(path, "read", "GLB exceeds the 32-bit container length limit");
  }
  std::vector<std::byte> bytes(static_cast<std::size_t>(unsignedSize));
  input.seekg(0, std::ios::beg);
  if (!input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) {
    fail(path, "read", "could not read complete GLB file");
  }
  const ByteSpan view(bytes.data(), bytes.size());
  if (readU32LE(view, 0) != kGlbMagic) fail(path, "container", "expected binary glTF (GLB) magic");
  if (readU32LE(view, 4) != 2) fail(path, "container", "only GLB version 2 is supported");
  if (readU32LE(view, 8) != bytes.size()) fail(path, "container", "GLB header length does not match file size");
  const auto jsonLength = static_cast<std::size_t>(readU32LE(view, 12));
  if (readU32LE(view, 16) != kJsonChunk || jsonLength > bytes.size() - 20) {
    fail(path, "container", "first GLB chunk must be a complete JSON chunk");
  }
  return bytes;
}

// Small SHA-256 implementation keeps content identity deterministic without adding a
// runtime dependency to the public asset module.
std::array<std::uint8_t, 32> sha256(ByteSpan input) {
  static constexpr std::array<std::uint32_t, 64> kRound = {
      0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
      0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
      0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
      0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
      0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
      0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
      0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
      0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u};
  std::array<std::uint32_t, 8> state = {0x6a09e667u,0xbb67ae85u,0x3c6ef372u,0xa54ff53au,
                                        0x510e527fu,0x9b05688cu,0x1f83d9abu,0x5be0cd19u};
  const std::uint64_t bitLength = static_cast<std::uint64_t>(input.size()) * 8u;
  const std::size_t blockCount = (input.size() + 9u + 63u) / 64u;
  std::array<std::uint8_t, 64> block{};
  for (std::size_t blockIndex = 0; blockIndex < blockCount; ++blockIndex) {
    block.fill(0);
    const std::size_t base = blockIndex * 64u;
    const std::size_t copied = base < input.size() ? std::min<std::size_t>(64, input.size() - base) : 0;
    for (std::size_t i = 0; i < copied; ++i) block[i] = std::to_integer<std::uint8_t>(input[base + i]);
    if (base <= input.size() && input.size() - base < 64u) block[input.size() - base] = 0x80u;
    if (blockIndex + 1 == blockCount) {
      for (std::size_t i = 0; i < 8; ++i) block[56u + i] = static_cast<std::uint8_t>(bitLength >> (56u - 8u * i));
    }
    std::array<std::uint32_t, 64> words{};
    for (std::size_t i = 0; i < 16; ++i) {
      const std::size_t j = i * 4;
      words[i] = (std::uint32_t(block[j]) << 24u) | (std::uint32_t(block[j + 1]) << 16u) |
                 (std::uint32_t(block[j + 2]) << 8u) | std::uint32_t(block[j + 3]);
    }
    for (std::size_t i = 16; i < 64; ++i) {
      const auto x = words[i - 15];
      const auto y = words[i - 2];
      const std::uint32_t s0 = std::rotr(x, 7) ^ std::rotr(x, 18) ^ (x >> 3u);
      const std::uint32_t s1 = std::rotr(y, 17) ^ std::rotr(y, 19) ^ (y >> 10u);
      words[i] = words[i - 16] + s0 + words[i - 7] + s1;
    }
    auto [a, b, c, d, e, f, g, h] = state;
    for (std::size_t i = 0; i < 64; ++i) {
      const std::uint32_t s1 = std::rotr(e, 6) ^ std::rotr(e, 11) ^ std::rotr(e, 25);
      const std::uint32_t choice = (e & f) ^ (~e & g);
      const std::uint32_t temp1 = h + s1 + choice + kRound[i] + words[i];
      const std::uint32_t s0 = std::rotr(a, 2) ^ std::rotr(a, 13) ^ std::rotr(a, 22);
      const std::uint32_t majority = (a & b) ^ (a & c) ^ (b & c);
      const std::uint32_t temp2 = s0 + majority;
      h = g; g = f; f = e; e = d + temp1; d = c; c = b; b = a; a = temp1 + temp2;
    }
    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
    state[4] += e; state[5] += f; state[6] += g; state[7] += h;
  }
  std::array<std::uint8_t, 32> digest{};
  for (std::size_t i = 0; i < state.size(); ++i) {
    for (std::size_t j = 0; j < 4; ++j) digest[i * 4 + j] = static_cast<std::uint8_t>(state[i] >> (24u - 8u * j));
  }
  return digest;
}

std::string hexDigest(const std::array<std::uint8_t, 32>& digest) {
  static constexpr char kHex[] = "0123456789abcdef";
  std::string text;
  text.reserve(64);
  for (const auto byte : digest) {
    text.push_back(kHex[byte >> 4u]);
    text.push_back(kHex[byte & 0x0fu]);
  }
  return text;
}

std::uint64_t generationFromDigest(const std::array<std::uint8_t, 32>& digest) {
  std::uint64_t result = 0;
  for (std::size_t i = 0; i < 8; ++i) result = (result << 8u) | digest[i];
  return result;
}

std::string canonicalAssetId(const std::filesystem::path& path) {
  std::error_code error;
  auto resolved = std::filesystem::canonical(path, error);
  if (error) {
    error.clear();
    resolved = std::filesystem::absolute(path, error);
  }
  if (error) resolved = path;
  return resolved.lexically_normal().generic_string();
}

std::string parseJsonString(std::string_view json, std::size_t& cursor) {
  if (cursor >= json.size() || json[cursor] != '"') return {};
  ++cursor;
  std::string value;
  while (cursor < json.size()) {
    const char ch = json[cursor++];
    if (ch == '"') return value;
    if (ch != '\\') {
      value.push_back(ch);
      continue;
    }
    if (cursor >= json.size()) return {};
    const char escape = json[cursor++];
    switch (escape) {
      case '"': value.push_back('"'); break;
      case '\\': value.push_back('\\'); break;
      case '/': value.push_back('/'); break;
      case 'b': value.push_back('\b'); break;
      case 'f': value.push_back('\f'); break;
      case 'n': value.push_back('\n'); break;
      case 'r': value.push_back('\r'); break;
      case 't': value.push_back('\t'); break;
      case 'u':
        if (cursor + 4 > json.size()) return {};
        cursor += 4;
        value.push_back('?');
        break;
      default: return {};
    }
  }
  return {};
}

std::vector<std::string> requiredExtensions(std::string_view json) {
  std::vector<std::string> required;
  std::size_t cursor = 0;
  std::size_t objectDepth = 0;
  const auto skipWhitespace = [&] {
    while (cursor < json.size() && (json[cursor] == ' ' || json[cursor] == '\n' ||
           json[cursor] == '\r' || json[cursor] == '\t')) ++cursor;
  };
  while (cursor < json.size()) {
    const char ch = json[cursor];
    if (ch == '{') {
      ++objectDepth;
      ++cursor;
    } else if (ch == '}') {
      if (objectDepth != 0) --objectDepth;
      ++cursor;
    } else if (ch == '"') {
      const auto key = parseJsonString(json, cursor);
      if (objectDepth != 1 || key != "extensionsRequired") continue;
      skipWhitespace();
      if (cursor >= json.size() || json[cursor] != ':') continue;
      ++cursor;
      skipWhitespace();
      if (cursor >= json.size() || json[cursor] != '[') return {};
      ++cursor;
      for (;;) {
        skipWhitespace();
        if (cursor < json.size() && json[cursor] == ',') {
          ++cursor;
          continue;
        }
        if (cursor >= json.size() || json[cursor] == ']') return required;
        if (json[cursor] != '"') return {};
        auto extension = parseJsonString(json, cursor);
        if (extension.empty()) return {};
        required.push_back(std::move(extension));
      }
    } else {
      ++cursor;
    }
  }
  return required;
}

std::span<const std::byte> bufferData(const fastgltf::Asset& asset, std::size_t bufferIndex,
                                      const std::filesystem::path& path, std::string_view stage,
                                      std::string_view node) {
  if (bufferIndex >= asset.buffers.size()) fail(path, stage, "buffer index is out of range", node);
  const auto& source = asset.buffers[bufferIndex].data;
  return std::visit([&](const auto& value) -> ByteSpan {
    using T = std::decay_t<decltype(value)>;
    if constexpr (std::is_same_v<T, fastgltf::sources::Array> || std::is_same_v<T, fastgltf::sources::Vector>) {
      return {value.bytes.data(), value.bytes.size()};
    } else if constexpr (std::is_same_v<T, fastgltf::sources::ByteView>) {
      return value.bytes;
    } else if constexpr (std::is_same_v<T, fastgltf::sources::URI>) {
      fail(path, stage, "external buffer URI is unsupported; embed binary buffers in the GLB", node);
    } else {
      fail(path, stage, "buffer data source was not loaded into CPU memory", node);
    }
  }, source);
}

ByteSpan checkedBufferView(const fastgltf::Asset& asset, std::size_t viewIndex,
                           const std::filesystem::path& path, std::string_view stage,
                           std::string_view node) {
  if (viewIndex >= asset.bufferViews.size()) fail(path, stage, "bufferView index is out of range", node);
  const auto& view = asset.bufferViews[viewIndex];
  const auto bytes = bufferData(asset, view.bufferIndex, path, stage, node);
  const auto& buffer = asset.buffers[view.bufferIndex];
  if (view.byteOffset > buffer.byteLength || view.byteLength > buffer.byteLength - view.byteOffset) {
    fail(path, stage, "bufferView byte range exceeds the buffer's declared byteLength", node);
  }
  if (view.byteOffset > bytes.size() || view.byteLength > bytes.size() - view.byteOffset) {
    fail(path, stage, "bufferView byte range exceeds its backing buffer", node);
  }
  return bytes.subspan(view.byteOffset, view.byteLength);
}

bool rangeFits(std::size_t offset, std::size_t count, std::size_t stride,
               std::size_t elementSize, std::size_t totalSize) {
  if (offset > totalSize) return false;
  if (count == 0) return true;
  if (stride < elementSize || elementSize > totalSize - offset) return false;
  const auto remaining = totalSize - offset - elementSize;
  return count - 1 <= remaining / stride;
}

void validateAccessor(const fastgltf::Asset& asset, std::size_t accessorIndex,
                      const std::filesystem::path& path, std::string_view stage,
                      std::string_view node) {
  if (accessorIndex >= asset.accessors.size()) fail(path, stage, "accessor index is out of range", node);
  const auto& accessor = asset.accessors[accessorIndex];
  if (accessor.type == fastgltf::AccessorType::Invalid || accessor.componentType == fastgltf::ComponentType::Invalid) {
    fail(path, stage, "accessor has an invalid type", node);
  }
  if (accessor.count > std::numeric_limits<std::uint32_t>::max()) {
    fail(path, stage, "accessor count exceeds the renderer's 32-bit vertex/index limit", node);
  }
  const auto elementSize = fastgltf::getElementByteSize(accessor.type, accessor.componentType);
  if (elementSize == 0) fail(path, stage, "accessor element has zero byte size", node);
  if (accessor.bufferViewIndex) {
    const auto viewBytes = checkedBufferView(asset, *accessor.bufferViewIndex, path, stage, node);
    const auto& view = asset.bufferViews[*accessor.bufferViewIndex];
    const auto stride = view.byteStride.value_or(elementSize);
    if (accessor.byteOffset % fastgltf::getComponentByteSize(accessor.componentType) != 0 ||
        !rangeFits(accessor.byteOffset, accessor.count, stride, elementSize, viewBytes.size())) {
      fail(path, stage, "accessor byte range/stride exceeds its bufferView", node);
    }
  } else if (!accessor.sparse && accessor.count != 0) {
    // A sparse-only accessor is legal and its unspecified base is all zero.
  }
  if (accessor.sparse) {
    const auto& sparse = *accessor.sparse;
    if (sparse.count > accessor.count) fail(path, stage, "sparse accessor count exceeds base accessor count", node);
    std::size_t indexSize = 0;
    switch (sparse.indexComponentType) {
      case fastgltf::ComponentType::UnsignedByte: indexSize = 1; break;
      case fastgltf::ComponentType::UnsignedShort: indexSize = 2; break;
      case fastgltf::ComponentType::UnsignedInt: indexSize = 4; break;
      default: fail(path, stage, "sparse accessor indices must be unsigned byte/short/int", node);
    }
    const auto indices = checkedBufferView(asset, sparse.indicesBufferView, path, stage, node);
    const auto values = checkedBufferView(asset, sparse.valuesBufferView, path, stage, node);
    if (!rangeFits(sparse.indicesByteOffset, sparse.count, indexSize, indexSize, indices.size()) ||
        !rangeFits(sparse.valuesByteOffset, sparse.count, elementSize, elementSize, values.size())) {
      fail(path, stage, "sparse accessor byte range exceeds its bufferView", node);
    }
    const auto sparseIndexBytes = indices.subspan(sparse.indicesByteOffset, sparse.count * indexSize);
    std::uint32_t previous = 0;
    for (std::size_t i = 0; i < sparse.count; ++i) {
      std::uint32_t value = 0;
      for (std::size_t b = 0; b < indexSize; ++b) {
        value |= std::uint32_t(std::to_integer<std::uint8_t>(sparseIndexBytes[i * indexSize + b])) << (8u * b);
      }
      if (value >= accessor.count || (i != 0 && value <= previous)) {
        fail(path, stage, "sparse accessor indices are unsorted, duplicated, or out of range", node);
      }
      previous = value;
    }
  }
}

const fastgltf::Accessor& getAccessor(const fastgltf::Asset& asset, std::size_t accessorIndex,
                                      fastgltf::AccessorType expectedType,
                                      const std::filesystem::path& path, std::string_view stage,
                                      std::string_view node) {
  validateAccessor(asset, accessorIndex, path, stage, node);
  const auto& accessor = asset.accessors[accessorIndex];
  if (accessor.type != expectedType) fail(path, stage, "accessor has the wrong vector type", node);
  return accessor;
}

bool isFloatComponent(fastgltf::ComponentType type) {
  return type == fastgltf::ComponentType::Float;
}

bool isFloatOrSignedNormalized(const fastgltf::Accessor& accessor) {
  if (accessor.componentType == fastgltf::ComponentType::Float) return !accessor.normalized;
  return accessor.normalized &&
         (accessor.componentType == fastgltf::ComponentType::Byte ||
          accessor.componentType == fastgltf::ComponentType::Short);
}

bool isFloatOrUnsignedNormalized(const fastgltf::Accessor& accessor) {
  if (accessor.componentType == fastgltf::ComponentType::Float) return !accessor.normalized;
  return accessor.normalized &&
         (accessor.componentType == fastgltf::ComponentType::UnsignedByte ||
          accessor.componentType == fastgltf::ComponentType::UnsignedShort);
}

std::vector<std::uint32_t> readIndices(const fastgltf::Asset& asset,
                                       const fastgltf::Primitive& primitive,
                                       std::size_t vertexCount,
                                       const std::filesystem::path& path,
                                       std::string_view node) {
  std::vector<std::uint32_t> indices;
  if (!primitive.indicesAccessor) {
    if (vertexCount % 3 != 0) fail(path, "indices", "non-indexed triangle vertex count is not divisible by three", node);
    indices.resize(vertexCount);
    for (std::size_t i = 0; i < vertexCount; ++i) indices[i] = static_cast<std::uint32_t>(i);
    return indices;
  }
  const auto& accessor = getAccessor(asset, *primitive.indicesAccessor, fastgltf::AccessorType::Scalar,
                                     path, "indices", node);
  if (accessor.normalized || (accessor.componentType != fastgltf::ComponentType::UnsignedByte &&
                              accessor.componentType != fastgltf::ComponentType::UnsignedShort &&
                              accessor.componentType != fastgltf::ComponentType::UnsignedInt)) {
    fail(path, "indices", "indices must use an unnormalized unsigned byte/short/int accessor", node);
  }
  if (accessor.count == 0 || accessor.count % 3 != 0) {
    fail(path, "indices", "triangle index count must be a non-zero multiple of three", node);
  }
  indices.reserve(accessor.count);
  for (std::size_t i = 0; i < accessor.count; ++i) {
    const auto index = fastgltf::getAccessorElement<std::uint32_t>(asset, accessor, i);
    if (index >= vertexCount) fail(path, "indices", "index references a vertex outside POSITION accessor", node);
    indices.push_back(index);
  }
  return indices;
}

glm::vec3 finiteNormal(glm::vec3 candidate, glm::vec3 fallback) {
  const float lengthSquared = glm::dot(candidate, candidate);
  if (!std::isfinite(lengthSquared) || lengthSquared < 1.0e-16f) return fallback;
  return candidate / std::sqrt(lengthSquared);
}

std::vector<glm::vec3> generatedNormals(const std::vector<glm::vec3>& positions,
                                        const std::vector<std::uint32_t>& indices) {
  std::vector<glm::vec3> accumulated(positions.size(), glm::vec3(0.0f));
  for (std::size_t i = 0; i < indices.size(); i += 3) {
    const auto a = indices[i];
    const auto b = indices[i + 1];
    const auto c = indices[i + 2];
    const glm::vec3 face = glm::cross(positions[b] - positions[a], positions[c] - positions[a]);
    if (!std::isfinite(face.x) || !std::isfinite(face.y) || !std::isfinite(face.z)) continue;
    accumulated[a] += face;
    accumulated[b] += face;
    accumulated[c] += face;
  }
  for (auto& normal : accumulated) normal = finiteNormal(normal, glm::vec3(0.0f, 1.0f, 0.0f));
  return accumulated;
}
void flattenTrianglesForNormals(std::vector<glm::vec3>& positions,
                                std::vector<glm::vec3>& normals,
                                std::vector<glm::vec2>& texcoords,
                                std::vector<std::uint32_t>& indices,
                                const std::filesystem::path& path,
                                std::string_view node) {
  if (indices.size() > kMaxResourceIndex) {
    fail(path, "NORMAL", "flat-normal vertex expansion exceeds 32-bit index range", node);
  }
  std::vector<glm::vec3> flatPositions;
  std::vector<glm::vec3> flatNormals;
  std::vector<glm::vec2> flatTexcoords;
  std::vector<std::uint32_t> flatIndices;
  flatPositions.reserve(indices.size());
  flatNormals.reserve(indices.size());
  flatTexcoords.reserve(indices.size());
  flatIndices.reserve(indices.size());
  for (std::size_t triangle = 0; triangle < indices.size(); triangle += 3) {
    const auto a = indices[triangle];
    const auto b = indices[triangle + 1];
    const auto c = indices[triangle + 2];
    const auto faceNormal = finiteNormal(glm::cross(positions[b] - positions[a], positions[c] - positions[a]),
                                         glm::vec3(0.0f, 1.0f, 0.0f));
    for (std::size_t corner = 0; corner < 3; ++corner) {
      const auto sourceIndex = indices[triangle + corner];
      const auto outputIndex = static_cast<std::uint32_t>(flatPositions.size());
      flatPositions.push_back(positions[sourceIndex]);
      flatNormals.push_back(faceNormal);
      flatTexcoords.push_back(texcoords[sourceIndex]);
      flatIndices.push_back(outputIndex);
    }
  }
  positions = std::move(flatPositions);
  normals = std::move(flatNormals);
  texcoords = std::move(flatTexcoords);
  indices = std::move(flatIndices);
}

void generateTangentsWithSplits(std::vector<glm::vec3>& positions,
                                std::vector<glm::vec3>& normals,
                                std::vector<glm::vec2>& texcoords,
                                std::vector<std::uint32_t>& indices,
                                std::vector<glm::vec4>& tangents,
                                const std::filesystem::path& path,
                                std::string_view node) {
  constexpr std::uint32_t kMissing = std::numeric_limits<std::uint32_t>::max();
  std::vector<std::array<std::uint32_t, 2>> variants(
      positions.size(), std::array<std::uint32_t, 2>{kMissing, kMissing});
  std::vector<glm::vec3> tangentSum(positions.size(), glm::vec3(0.0f));
  std::vector<glm::vec3> bitangentSum(positions.size(), glm::vec3(0.0f));
  std::vector<std::uint32_t> sourceVertex(positions.size());
  for (std::size_t i = 0; i < sourceVertex.size(); ++i) sourceVertex[i] = static_cast<std::uint32_t>(i);
  for (std::size_t triangle = 0; triangle < indices.size(); triangle += 3) {
    const std::array<std::uint32_t, 3> original{
        indices[triangle], indices[triangle + 1], indices[triangle + 2]};
    const auto a = original[0];
    const auto b = original[1];
    const auto c = original[2];
    const glm::vec3 edge1 = positions[b] - positions[a];
    const glm::vec3 edge2 = positions[c] - positions[a];
    const glm::vec2 uv1 = texcoords[b] - texcoords[a];
    const glm::vec2 uv2 = texcoords[c] - texcoords[a];
    const float determinant = uv1.x * uv2.y - uv1.y * uv2.x;
    if (!std::isfinite(determinant) || std::abs(determinant) < 1.0e-12f) continue;
    const float inverse = 1.0f / determinant;
    const glm::vec3 tangent = (edge1 * uv2.y - edge2 * uv1.y) * inverse;
    const glm::vec3 bitangent = (edge2 * uv1.x - edge1 * uv2.x) * inverse;
    if (!std::isfinite(tangent.x) || !std::isfinite(tangent.y) || !std::isfinite(tangent.z) ||
        !std::isfinite(bitangent.x) || !std::isfinite(bitangent.y) || !std::isfinite(bitangent.z)) continue;
    for (std::size_t corner = 0; corner < 3; ++corner) {
      const auto sourceIndex = sourceVertex[original[corner]];
      const glm::vec3 normal = normals[sourceIndex];
      glm::vec3 orthogonalTangent = tangent - normal * glm::dot(normal, tangent);
      const float tangentLength = glm::dot(orthogonalTangent, orthogonalTangent);
      if (!std::isfinite(tangentLength) || tangentLength < 1.0e-16f) continue;
      orthogonalTangent /= std::sqrt(tangentLength);
      const float orientation = glm::dot(glm::cross(normal, orthogonalTangent), bitangent);
      const std::size_t signSlot = orientation < 0.0f ? 1u : 0u;
      auto& remap = variants[sourceIndex][signSlot];
      if (remap == kMissing) {
        const auto otherSlot = 1u - signSlot;
        if (variants[sourceIndex][otherSlot] == kMissing) {
          remap = sourceIndex;
        } else {
          if (positions.size() >= kMaxResourceIndex) {
            fail(path, "TANGENT", "tangent handedness split exceeds 32-bit index range", node);
          }
          remap = static_cast<std::uint32_t>(positions.size());
          positions.push_back(positions[sourceIndex]);
          normals.push_back(normals[sourceIndex]);
          texcoords.push_back(texcoords[sourceIndex]);
          sourceVertex.push_back(sourceIndex);
          tangentSum.emplace_back(0.0f);
          bitangentSum.emplace_back(0.0f);
        }
      }
      indices[triangle + corner] = remap;
      tangentSum[remap] += orthogonalTangent;
      bitangentSum[remap] += bitangent;
    }
  }
  tangents.assign(positions.size(), glm::vec4(0.0f));
  for (std::size_t i = 0; i < positions.size(); ++i) {
    const glm::vec3 normal = normals[i];
    glm::vec3 tangent = tangentSum[i] - normal * glm::dot(normal, tangentSum[i]);
    const float lengthSquared = glm::dot(tangent, tangent);
    if (!std::isfinite(lengthSquared) || lengthSquared < 1.0e-16f) continue;
    tangent /= std::sqrt(lengthSquared);
    const float handedness = glm::dot(glm::cross(normal, tangent), bitangentSum[i]) < 0.0f ? -1.0f : 1.0f;
    tangents[i] = glm::vec4(tangent, handedness);
  }
}


bool finiteMatrix(const glm::mat4& matrix) {
  for (int column = 0; column < 4; ++column) {
    for (int row = 0; row < 4; ++row) {
      if (!std::isfinite(matrix[column][row])) return false;
    }
  }
  return true;
}
bool affineMatrix(const glm::mat4& matrix) {
  constexpr float kTolerance = 1.0e-5f;
  return std::abs(matrix[0][3]) <= kTolerance && std::abs(matrix[1][3]) <= kTolerance &&
         std::abs(matrix[2][3]) <= kTolerance && std::abs(matrix[3][3] - 1.0f) <= kTolerance;
}

glm::mat4 nodeLocalMatrix(const fastgltf::Node& node) {
  if (const auto* trs = std::get_if<fastgltf::TRS>(&node.transform)) {
    const glm::vec3 translation(static_cast<float>(trs->translation[0]), static_cast<float>(trs->translation[1]),
                                static_cast<float>(trs->translation[2]));
    const glm::vec3 scale(static_cast<float>(trs->scale[0]), static_cast<float>(trs->scale[1]),
                          static_cast<float>(trs->scale[2]));
    const glm::quat rotation(static_cast<float>(trs->rotation[3]), static_cast<float>(trs->rotation[0]),
                             static_cast<float>(trs->rotation[1]), static_cast<float>(trs->rotation[2]));
    if (!std::isfinite(glm::dot(rotation, rotation)) || glm::dot(rotation, rotation) < 1.0e-16f) {
      return glm::mat4(0.0f);
    }
    const glm::mat4 translationMatrix = glm::translate(glm::mat4(1.0f), translation);
    const glm::mat4 rotationMatrix = glm::mat4_cast(glm::normalize(rotation));
    const glm::mat4 scaleMatrix = glm::scale(glm::mat4(1.0f), scale);
    return translationMatrix * rotationMatrix * scaleMatrix;
  }
  const auto& source = std::get<fastgltf::math::nmat4x4>(node.transform);
  glm::mat4 matrix(0.0f);
  for (std::size_t column = 0; column < 4; ++column) {
    for (std::size_t row = 0; row < 4; ++row) matrix[column][row] = static_cast<float>(source[column][row]);
  }
  return matrix;
}

fastgltf::MimeType imageMimeType(const fastgltf::DataSource& source) {
  return std::visit([](const auto& value) -> fastgltf::MimeType {
    using T = std::decay_t<decltype(value)>;
    if constexpr (std::is_same_v<T, fastgltf::sources::BufferView> ||
                  std::is_same_v<T, fastgltf::sources::URI> ||
                  std::is_same_v<T, fastgltf::sources::Array> ||
                  std::is_same_v<T, fastgltf::sources::Vector> ||
                  std::is_same_v<T, fastgltf::sources::ByteView> ||
                  std::is_same_v<T, fastgltf::sources::CustomBuffer>) return value.mimeType;
    return fastgltf::MimeType::None;
  }, source);
}

ByteSpan imageBytes(const fastgltf::Asset& asset, const fastgltf::Image& image,
                    const std::filesystem::path& path, std::string_view node,
                    std::size_t imageIndex) {
  const auto where = "image[" + std::to_string(imageIndex) + "]";
  return std::visit([&](const auto& source) -> ByteSpan {
    using T = std::decay_t<decltype(source)>;
    if constexpr (std::is_same_v<T, fastgltf::sources::Array> || std::is_same_v<T, fastgltf::sources::Vector>) {
      return {source.bytes.data(), source.bytes.size()};
    } else if constexpr (std::is_same_v<T, fastgltf::sources::ByteView>) {
      return source.bytes;
    } else if constexpr (std::is_same_v<T, fastgltf::sources::BufferView>) {
      return checkedBufferView(asset, source.bufferViewIndex, path, "image decode", node);
    } else if constexpr (std::is_same_v<T, fastgltf::sources::URI>) {
      fail(path, "image decode", "external image URI is unsupported; embed PNG/JPEG data in the GLB for stable asset identity", node);
    } else {
      fail(path, "image decode", where + " has no decodable embedded/local image data", node);
    }
  }, image.data);
}

struct ImageKey final {
  std::size_t imageIndex = 0;
  render3d::ImageColorSpace colorSpace = render3d::ImageColorSpace::Linear;
  friend bool operator<(const ImageKey& a, const ImageKey& b) {
    return a.imageIndex < b.imageIndex || (a.imageIndex == b.imageIndex && a.colorSpace < b.colorSpace);
  }
};

struct Importer final {
  const std::filesystem::path sourcePath;
  const std::string assetId;
  const std::uint64_t generation;
  const fastgltf::Asset& gltf;
  Asset output;
  std::map<ImageKey, std::shared_ptr<const render3d::ImageData>> imageCache;
  std::map<std::size_t, std::shared_ptr<const render3d::Material>> materialCache;
  std::map<std::pair<std::size_t, std::size_t>, std::shared_ptr<const render3d::MeshData>> meshCache;
  std::vector<std::size_t> flattenedMeshIndices;

  Importer(const std::filesystem::path& originalPath, const std::filesystem::path& resolvedPath,
           std::string identity, std::uint64_t version, const fastgltf::Asset& parsed,
           std::string sha)
      : sourcePath(originalPath), assetId(std::move(identity)), generation(version), gltf(parsed) {
    output.source = resolvedPath;
    output.sourceSha256 = std::move(sha);
    flattenedMeshIndices.resize(gltf.meshes.size() + 1, 0);
    for (std::size_t i = 0; i < gltf.meshes.size(); ++i) {
      if (flattenedMeshIndices[i] > kMaxResourceIndex) fail(sourcePath, "mesh", "mesh primitive identity exceeds 32-bit resource range");
      const auto primitiveCount = gltf.meshes[i].primitives.size();
      if (primitiveCount > kMaxResourceIndex - flattenedMeshIndices[i]) {
        fail(sourcePath, "mesh", "mesh primitive identity exceeds 32-bit resource range");
      }
      flattenedMeshIndices[i + 1] = flattenedMeshIndices[i] + primitiveCount;
    }
    if (flattenedMeshIndices.back() > kMaxResourceIndex) fail(sourcePath, "mesh", "mesh primitive identity exceeds 32-bit resource range");
  }

  std::shared_ptr<const render3d::ImageData> decodeImage(std::size_t imageIndex,
                                                        render3d::ImageColorSpace colorSpace,
                                                        std::string_view node) {
    if (imageIndex >= gltf.images.size()) fail(sourcePath, "image", "texture references an image index out of range", node);
    const ImageKey key{imageIndex, colorSpace};
    if (const auto found = imageCache.find(key); found != imageCache.end()) return found->second;
    const auto bytes = imageBytes(gltf, gltf.images[imageIndex], sourcePath, node, imageIndex);
    if (bytes.empty()) fail(sourcePath, "image decode", "embedded image has no data", node);
    if (bytes.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
      fail(sourcePath, "image decode", "encoded image exceeds stb_image's input size limit", node);
    }
    const bool png = bytes.size() >= 8 && std::to_integer<std::uint8_t>(bytes[0]) == 0x89u &&
                     std::memcmp(bytes.data() + 1, "PNG\r\n\x1a\n", 7) == 0;
    const bool jpeg = bytes.size() >= 3 && std::to_integer<std::uint8_t>(bytes[0]) == 0xffu &&
                      std::to_integer<std::uint8_t>(bytes[1]) == 0xd8u &&
                      std::to_integer<std::uint8_t>(bytes[2]) == 0xffu;
    const auto mime = imageMimeType(gltf.images[imageIndex].data);
    if ((!png && !jpeg) || (mime != fastgltf::MimeType::None &&
                             ((mime == fastgltf::MimeType::PNG && !png) ||
                              (mime == fastgltf::MimeType::JPEG && !jpeg) ||
                              (mime != fastgltf::MimeType::PNG && mime != fastgltf::MimeType::JPEG)))) {
      fail(sourcePath, "image decode", "image must be a valid embedded PNG or JPEG", node);
    }
    int width = 0, height = 0, channels = 0;
    stbi_uc* decoded = stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(bytes.data()),
                                             static_cast<int>(bytes.size()), &width, &height, &channels, 4);
    if (!decoded) {
      const char* reason = stbi_failure_reason();
      fail(sourcePath, "image decode", "stb_image could not decode image[" + std::to_string(imageIndex) + "]: " +
           (reason ? reason : "unknown decoder error"), node);
    }
    std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(decoded, &stbi_image_free);
    if (width <= 0 || height <= 0 || std::uint64_t(width) * std::uint64_t(height) >
        std::numeric_limits<std::size_t>::max() / 4u) {
      fail(sourcePath, "image decode", "decoded image dimensions are invalid or overflow RGBA8 storage", node);
    }
    auto image = std::make_shared<render3d::ImageData>();
    image->width = static_cast<std::uint32_t>(width);
    image->height = static_cast<std::uint32_t>(height);
    const auto pixelBytes = static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u;
    image->rgba8.resize(pixelBytes);
    std::memcpy(image->rgba8.data(), pixels.get(), pixelBytes);
    image->assetId = assetId;
    image->generation = generation;
    image->imageIndex = static_cast<std::uint32_t>(imageIndex);
    image->colorSpace = colorSpace;
    auto immutable = std::shared_ptr<const render3d::ImageData>(std::move(image));
    imageCache.emplace(key, immutable);
    return immutable;
  }

  std::shared_ptr<const render3d::ImageData> textureImage(const fastgltf::TextureInfo& info,
                                                          render3d::ImageColorSpace colorSpace,
                                                          std::string_view node,
                                                          std::size_t materialIndex,
                                                          std::string_view semantic) {
    if (info.texCoordIndex != 0) {
      fail(sourcePath, "material", "material[" + std::to_string(materialIndex) + "] " + std::string(semantic) +
           " texture requests TEXCOORD_" + std::to_string(info.texCoordIndex) + "; only UV0 is supported", node);
    }
    if (info.transform) {
      fail(sourcePath, "material", "KHR_texture_transform is not supported for material[" +
           std::to_string(materialIndex) + "] " + std::string(semantic), node);
    }
    if (info.textureIndex >= gltf.textures.size()) {
      fail(sourcePath, "material", "material[" + std::to_string(materialIndex) + "] " + std::string(semantic) +
           " texture index is out of range", node);
    }
    const auto& texture = gltf.textures[info.textureIndex];
    if (!texture.imageIndex) {
      fail(sourcePath, "material", "texture[" + std::to_string(info.textureIndex) +
           "] has no core PNG/JPEG image source (texture compression extensions are unsupported)", node);
    }
    return decodeImage(*texture.imageIndex, colorSpace, node);
  }

  std::shared_ptr<const render3d::Material> material(std::optional<std::size_t> materialIndex,
                                                      std::string_view node) {
    const std::size_t key = materialIndex.value_or(std::numeric_limits<std::size_t>::max());
    if (const auto found = materialCache.find(key); found != materialCache.end()) return found->second;
    auto result = std::make_shared<render3d::Material>();
    result->assetId = assetId;
    result->generation = generation;
    if (materialIndex && *materialIndex > kMaxResourceIndex) {
      fail(sourcePath, "material", "material index exceeds the renderer's 32-bit resource range", node);
    }
    result->materialIndex = materialIndex ? static_cast<std::uint32_t>(*materialIndex) : kMaxResourceIndex;
    if (!materialIndex) {
      result->metallic = 1.0f;
      result->roughness = 1.0f;
      result->doubleSided = false;
      auto immutable = std::shared_ptr<const render3d::Material>(std::move(result));
      materialCache.emplace(key, immutable);
      return immutable;
    }
    if (*materialIndex >= gltf.materials.size()) {
      fail(sourcePath, "material", "primitive material index is out of range", node);
    }
    const auto& input = gltf.materials[*materialIndex];
    result->doubleSided = input.doubleSided;
    const std::string prefix = "material[" + std::to_string(*materialIndex) + "]";
    if (input.alphaMode != fastgltf::AlphaMode::Opaque) {
      fail(sourcePath, "material", prefix + " uses alpha mode MASK/BLEND; this importer supports opaque materials only", node);
    }
    const auto& pbr = input.pbrData;
    result->baseColor = glm::vec4(static_cast<float>(pbr.baseColorFactor[0]), static_cast<float>(pbr.baseColorFactor[1]),
                                  static_cast<float>(pbr.baseColorFactor[2]), static_cast<float>(pbr.baseColorFactor[3]));
    result->metallic = static_cast<float>(pbr.metallicFactor);
    result->roughness = static_cast<float>(pbr.roughnessFactor);
    result->emissive = glm::vec3(static_cast<float>(input.emissiveFactor[0]), static_cast<float>(input.emissiveFactor[1]),
                                 static_cast<float>(input.emissiveFactor[2]));
    result->emissiveStrength = static_cast<float>(input.emissiveStrength);
    result->normalScale = 1.0f;
    result->occlusionStrength = 1.0f;
    const auto finite = [](float value) { return std::isfinite(value); };
    const auto inUnitRange = [&](float value) { return finite(value) && value >= 0.0f && value <= 1.0f; };
    if (!inUnitRange(result->baseColor.x) || !inUnitRange(result->baseColor.y) ||
        !inUnitRange(result->baseColor.z) || !inUnitRange(result->baseColor.w) ||
        !inUnitRange(result->metallic) || !inUnitRange(result->roughness) ||
        !inUnitRange(result->emissive.x) || !inUnitRange(result->emissive.y) ||
        !inUnitRange(result->emissive.z) || !finite(result->emissiveStrength) ||
        result->emissiveStrength < 0.0f) {
      fail(sourcePath, "material", prefix + " contains non-finite or out-of-range PBR factors", node);
    }
    if (pbr.baseColorTexture) {
      result->baseColorImage = textureImage(*pbr.baseColorTexture, render3d::ImageColorSpace::SRGB,
                                            node, *materialIndex, "baseColor");
    }
    if (pbr.metallicRoughnessTexture) {
      result->metallicRoughnessImage = textureImage(*pbr.metallicRoughnessTexture, render3d::ImageColorSpace::Linear,
                                                    node, *materialIndex, "metallicRoughness");
    }
    if (input.normalTexture) {
      result->normalScale = static_cast<float>(input.normalTexture->scale);
      if (!finite(result->normalScale)) fail(sourcePath, "material", prefix + " normal scale is not finite", node);
      result->normalImage = textureImage(*input.normalTexture, render3d::ImageColorSpace::Linear,
                                         node, *materialIndex, "normal");
    }
    if (input.occlusionTexture) {
      result->occlusionStrength = static_cast<float>(input.occlusionTexture->strength);
      if (!finite(result->occlusionStrength) || result->occlusionStrength < 0.0f || result->occlusionStrength > 1.0f) {
        fail(sourcePath, "material", prefix + " occlusion strength is outside [0,1]", node);
      }
      result->occlusionImage = textureImage(*input.occlusionTexture, render3d::ImageColorSpace::Linear,
                                            node, *materialIndex, "occlusion");
    }
    if (input.emissiveTexture) {
      result->emissiveImage = textureImage(*input.emissiveTexture, render3d::ImageColorSpace::SRGB,
                                           node, *materialIndex, "emissive");
    }
    auto immutable = std::shared_ptr<const render3d::Material>(std::move(result));
    materialCache.emplace(key, immutable);
    return immutable;
  }

  std::shared_ptr<const render3d::MeshData> mesh(std::size_t meshIndex, std::size_t primitiveIndex,
                                                std::string_view node) {
    const auto key = std::make_pair(meshIndex, primitiveIndex);
    if (const auto found = meshCache.find(key); found != meshCache.end()) return found->second;
    if (meshIndex >= gltf.meshes.size() || primitiveIndex >= gltf.meshes[meshIndex].primitives.size()) {
      fail(sourcePath, "mesh", "mesh or primitive index is out of range", node);
    }
    const auto& primitive = gltf.meshes[meshIndex].primitives[primitiveIndex];
    if (primitive.type != fastgltf::PrimitiveType::Triangles) {
      fail(sourcePath, "mesh", "mesh primitive mode is not TRIANGLES", node);
    }
    if (!primitive.targets.empty()) {
      fail(sourcePath, "mesh", "morph targets are unsupported; export a static mesh", node);
    }
    if (primitive.dracoCompression) {
      fail(sourcePath, "mesh", "KHR_draco_mesh_compression is unsupported; export uncompressed triangles", node);
    }
    const auto positionAttribute = primitive.findAttribute("POSITION");
    if (positionAttribute == primitive.attributes.end()) fail(sourcePath, "mesh", "primitive is missing POSITION", node);
    const auto& positionAccessor = getAccessor(gltf, positionAttribute->accessorIndex, fastgltf::AccessorType::Vec3,
                                               sourcePath, "POSITION", node);
    if (!isFloatComponent(positionAccessor.componentType) || positionAccessor.normalized) {
      fail(sourcePath, "POSITION", "positions must use unnormalized FLOAT components", node);
    }
    if (positionAccessor.count == 0) fail(sourcePath, "POSITION", "position accessor is empty", node);
    std::vector<glm::vec3> positions;
    positions.reserve(positionAccessor.count);
    for (std::size_t i = 0; i < positionAccessor.count; ++i) {
      const auto value = fastgltf::getAccessorElement<fastgltf::math::fvec3>(gltf, positionAccessor, i);
      glm::vec3 position(static_cast<float>(value[0]), static_cast<float>(value[1]), static_cast<float>(value[2]));
      if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z)) {
        fail(sourcePath, "POSITION", "position accessor contains NaN or infinity", node);
      }
      positions.push_back(position);
    }
    auto indices = readIndices(gltf, primitive, positions.size(), sourcePath, node);
    std::vector<glm::vec3> normals;
    const auto normalAttribute = primitive.findAttribute("NORMAL");
    const bool normalsProvided = normalAttribute != primitive.attributes.end();
    if (normalsProvided) {
      const auto& accessor = getAccessor(gltf, normalAttribute->accessorIndex, fastgltf::AccessorType::Vec3,
                                         sourcePath, "NORMAL", node);
      if (accessor.count != positions.size() || !isFloatOrSignedNormalized(accessor)) {
        fail(sourcePath, "NORMAL", "normal accessor must match POSITION count and use FLOAT or normalized signed integer data", node);
      }
      normals.reserve(accessor.count);
      for (std::size_t i = 0; i < accessor.count; ++i) {
        const auto value = fastgltf::getAccessorElement<fastgltf::math::fvec3>(gltf, accessor, i);
        normals.emplace_back(static_cast<float>(value[0]), static_cast<float>(value[1]), static_cast<float>(value[2]));
        if (!std::isfinite(normals.back().x) || !std::isfinite(normals.back().y) ||
            !std::isfinite(normals.back().z)) {
          fail(sourcePath, "NORMAL", "normal accessor contains NaN or infinity", node);
        }
      }
      const auto generated = generatedNormals(positions, indices);
      for (std::size_t i = 0; i < normals.size(); ++i) normals[i] = finiteNormal(normals[i], generated[i]);
    }
    std::vector<glm::vec2> texcoords(positions.size(), glm::vec2(0.0f));
    const auto uvAttribute = primitive.findAttribute("TEXCOORD_0");
    if (uvAttribute != primitive.attributes.end()) {
      const auto& accessor = getAccessor(gltf, uvAttribute->accessorIndex, fastgltf::AccessorType::Vec2,
                                         sourcePath, "TEXCOORD_0", node);
      if (accessor.count != positions.size() || !isFloatOrUnsignedNormalized(accessor)) {
        fail(sourcePath, "TEXCOORD_0", "UV0 accessor must match POSITION count and use FLOAT or normalized integer data", node);
      }
      for (std::size_t i = 0; i < accessor.count; ++i) {
        const auto value = fastgltf::getAccessorElement<fastgltf::math::fvec2>(gltf, accessor, i);
        texcoords[i] = glm::vec2(static_cast<float>(value[0]), static_cast<float>(value[1]));
        if (!std::isfinite(texcoords[i].x) || !std::isfinite(texcoords[i].y)) {
          fail(sourcePath, "TEXCOORD_0", "UV accessor contains NaN or infinity", node);
        }
      }
    }
    if (!normalsProvided) {
      flattenTrianglesForNormals(positions, normals, texcoords, indices, sourcePath, node);
    }
    std::vector<glm::vec4> tangents(positions.size(), glm::vec4(0.0f));
    const auto tangentAttribute = primitive.findAttribute("TANGENT");
    if (normalsProvided && tangentAttribute != primitive.attributes.end()) {
      const auto& accessor = getAccessor(gltf, tangentAttribute->accessorIndex, fastgltf::AccessorType::Vec4,
                                         sourcePath, "TANGENT", node);
      if (accessor.count != positions.size() || !isFloatOrSignedNormalized(accessor)) {
        fail(sourcePath, "TANGENT", "tangent accessor must match POSITION count and use FLOAT or normalized signed integer data", node);
      }
      for (std::size_t i = 0; i < accessor.count; ++i) {
        const auto value = fastgltf::getAccessorElement<fastgltf::math::fvec4>(gltf, accessor, i);
        glm::vec3 tangent(static_cast<float>(value[0]), static_cast<float>(value[1]), static_cast<float>(value[2]));
        const float handedness = static_cast<float>(value[3]);
        if (!std::isfinite(tangent.x) || !std::isfinite(tangent.y) || !std::isfinite(tangent.z) ||
            !std::isfinite(handedness) || std::abs(std::abs(handedness) - 1.0f) >= 0.01f) {
          fail(sourcePath, "TANGENT", "tangent accessor contains non-finite data or handedness other than +/-1", node);
        }
        tangent -= normals[i] * glm::dot(normals[i], tangent);
        tangent = finiteNormal(tangent, glm::vec3(0.0f));
        if (glm::dot(tangent, tangent) > 0.5f) {
          tangents[i] = glm::vec4(tangent, handedness < 0.0f ? -1.0f : 1.0f);
        }
      }
    } else {
      generateTangentsWithSplits(positions, normals, texcoords, indices, tangents, sourcePath, node);
    }
    auto result = std::make_shared<render3d::MeshData>();
    result->vertices.reserve(positions.size());
    for (std::size_t i = 0; i < positions.size(); ++i) {
      render3d::Vertex vertex;
      vertex.position = positions[i];
      vertex.normal = normals[i];
      vertex.texCoord = texcoords[i];
      vertex.tangent = tangents[i];
      result->vertices.push_back(vertex);
    }
    result->indices = std::move(indices);
    result->assetId = assetId;
    result->generation = generation;
    result->meshIndex = static_cast<std::uint32_t>(flattenedMeshIndices[meshIndex] + primitiveIndex);
    auto immutable = std::shared_ptr<const render3d::MeshData>(std::move(result));
    meshCache.emplace(key, immutable);
    return immutable;
  }

  void traverseNode(std::size_t nodeIndex, const glm::mat4& parentTransform,
                    std::vector<std::uint8_t>& state) {
    if (nodeIndex >= gltf.nodes.size()) fail(sourcePath, "hierarchy", "scene references a node index out of range");
    if (state[nodeIndex] == 1) fail(sourcePath, "hierarchy", "cycle detected in node children", nodeLabel(gltf.nodes[nodeIndex], nodeIndex));
    if (state[nodeIndex] == 2) fail(sourcePath, "hierarchy", "node is referenced more than once in the selected scene", nodeLabel(gltf.nodes[nodeIndex], nodeIndex));
    state[nodeIndex] = 1;
    const auto& node = gltf.nodes[nodeIndex];
    const std::string label = nodeLabel(node, nodeIndex);
    if (node.skinIndex) fail(sourcePath, "hierarchy", "skinned nodes are unsupported; export static geometry", label);
    const glm::mat4 local = nodeLocalMatrix(node);
    if (!finiteMatrix(local)) fail(sourcePath, "transform", "node local transform contains NaN or infinity", label);
    if (!affineMatrix(local)) fail(sourcePath, "transform", "node local matrix is projective; glTF node transforms must be affine", label);
    const glm::mat4 world = parentTransform * local;
    if (!finiteMatrix(world)) fail(sourcePath, "transform", "node transform contains NaN or infinity", label);
    const float determinant = glm::determinant(world);
    if (!std::isfinite(determinant) || std::abs(determinant) < 1.0e-8f) {
      fail(sourcePath, "transform", "node world transform is singular or not invertible", label);
    }
    if (node.meshIndex) {
      if (*node.meshIndex >= gltf.meshes.size()) fail(sourcePath, "hierarchy", "node mesh index is out of range", label);
      const auto& gltfMesh = gltf.meshes[*node.meshIndex];
      for (std::size_t primitiveIndex = 0; primitiveIndex < gltfMesh.primitives.size(); ++primitiveIndex) {
        const auto& primitive = gltfMesh.primitives[primitiveIndex];
        auto meshHandle = mesh(*node.meshIndex, primitiveIndex, label);
        auto materialHandle = material(primitive.materialIndex, label);
        if (primitive.findAttribute("TEXCOORD_0") == primitive.attributes.end()) {
          if (materialHandle->baseColorImage)
            fail(sourcePath, "material", "baseColor texture requires TEXCOORD_0, but this primitive has no UV0", label);
          if (materialHandle->metallicRoughnessImage)
            fail(sourcePath, "material", "metallicRoughness texture requires TEXCOORD_0, but this primitive has no UV0", label);
          if (materialHandle->normalImage)
            fail(sourcePath, "material", "normal texture requires TEXCOORD_0, but this primitive has no UV0", label);
          if (materialHandle->emissiveImage)
            fail(sourcePath, "material", "emissive texture requires TEXCOORD_0, but this primitive has no UV0", label);
          if (materialHandle->occlusionImage)
            fail(sourcePath, "material", "occlusion texture requires TEXCOORD_0, but this primitive has no UV0", label);
        }
        render3d::SceneObject object;
        object.mesh = std::move(meshHandle);
        object.material = std::move(materialHandle);
        object.transform = world;
        object.name = label;
        output.stats.vertexCount += object.mesh->vertices.size();
        output.stats.triangleCount += object.mesh->indices.size() / 3;
        output.objects.push_back(std::move(object));
        ++output.stats.primitiveCount;
      }
    }
    ++output.stats.nodeCount;
    for (const auto child : node.children) {
      if (child >= gltf.nodes.size()) fail(sourcePath, "hierarchy", "child node index is out of range", label);
      traverseNode(child, world, state);
    }
    state[nodeIndex] = 2;
  }

  Asset finish() {
    std::vector<std::size_t> rootNodes;
    if (gltf.defaultScene) {
      if (*gltf.defaultScene >= gltf.scenes.size()) fail(sourcePath, "scene", "default scene index is out of range");
      rootNodes = gltf.scenes[*gltf.defaultScene].nodeIndices;
    } else if (!gltf.scenes.empty()) {
      rootNodes = gltf.scenes.front().nodeIndices;
    } else {
      std::vector<bool> child(gltf.nodes.size(), false);
      for (std::size_t i = 0; i < gltf.nodes.size(); ++i) {
        for (const auto index : gltf.nodes[i].children) {
          if (index >= gltf.nodes.size()) fail(sourcePath, "hierarchy", "child node index is out of range", nodeLabel(gltf.nodes[i], i));
          child[index] = true;
        }
      }
      for (std::size_t i = 0; i < child.size(); ++i) if (!child[i]) rootNodes.push_back(i);
    }
    std::vector<std::uint8_t> state(gltf.nodes.size(), 0);
    for (const auto root : rootNodes) traverseNode(root, glm::mat4(1.0f), state);
    if (output.objects.empty()) fail(sourcePath, "scene", "selected scene contains no renderable triangle primitives");
    output.stats.materialCount = materialCache.size();
    output.stats.imageCount = imageCache.size();
    return std::move(output);
  }
};

}  // namespace

Asset loadGlb(const std::filesystem::path& path) {
  if (path.empty()) fail(path, "input", "GLB path is empty");
  auto bytes = readFile(path);
  const ByteSpan sourceBytes(bytes.data(), bytes.size());
  const auto jsonLength = static_cast<std::size_t>(readU32LE(sourceBytes, 12));
  std::string_view json(reinterpret_cast<const char*>(bytes.data() + 20), jsonLength);
  while (!json.empty() && (json.back() == '\0' || json.back() == ' ' || json.back() == '\n' || json.back() == '\r' || json.back() == '\t')) {
    json.remove_suffix(1);
  }
  for (const auto& extension : requiredExtensions(json)) {
    if (extension != fastgltf::extensions::KHR_materials_emissive_strength) {
      fail(path, "extensions", "required extension '" + extension +
           "' is unsupported; supported required extension: KHR_materials_emissive_strength");
    }
  }
  std::error_code pathError;
  auto resolvedPath = std::filesystem::canonical(path, pathError);
  if (pathError) fail(path, "path", "could not resolve GLB path: " + pathError.message());
  auto dataResult = fastgltf::GltfDataBuffer::FromSpan(std::span<std::byte>(bytes.data(), bytes.size()));
  if (!dataResult) {
    fail(path, "fastgltf input", std::string(fastgltf::getErrorName(dataResult.error())) + ": " +
         std::string(fastgltf::getErrorMessage(dataResult.error())));
  }
  auto input = std::move(dataResult.get());
  const auto extensions = fastgltf::Extensions::KHR_materials_emissive_strength |
                          fastgltf::Extensions::KHR_texture_transform;
  fastgltf::Parser parser(extensions);
  const auto options = fastgltf::Options::None;
  auto parseResult = parser.loadGltfBinary(input, resolvedPath.parent_path(), options);
  if (!parseResult) {
    fail(path, "fastgltf parse", std::string(fastgltf::getErrorName(parseResult.error())) + ": " +
         std::string(fastgltf::getErrorMessage(parseResult.error())) +
         "; verify GLB 2.0 structure, required extensions, accessors, and referenced files");
  }
  auto parsed = std::move(parseResult.get());
  if (!parsed.animations.empty()) fail(path, "animations", "animated GLBs are unsupported; export a static mesh asset");
  for (const auto& extension : parsed.extensionsRequired) {
    if (extension != fastgltf::extensions::KHR_materials_emissive_strength) {
      fail(path, "extensions", "required extension '" + extension +
           "' is unsupported; supported required extension: KHR_materials_emissive_strength");
    }
  }
  const auto digest = sha256(sourceBytes);
  const auto digestHex = hexDigest(digest);
  Importer importer(path, resolvedPath, canonicalAssetId(resolvedPath), generationFromDigest(digest), parsed, digestHex);
  return importer.finish();
}

}  // namespace wyrm::assets
