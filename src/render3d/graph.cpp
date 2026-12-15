#include "graph.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <queue>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace wyrm::render3d::graph {
namespace {

constexpr std::uint8_t kKnownUsageBits = static_cast<std::uint8_t>(Usage::Sampled) |
                                         static_cast<std::uint8_t>(Usage::ColorAttachment) |
                                         static_cast<std::uint8_t>(Usage::DepthAttachment) |
                                         static_cast<std::uint8_t>(Usage::TransferSource) |
                                         static_cast<std::uint8_t>(Usage::TransferDestination);

bool isDepthFormat(Format format) { return format == Format::D32Float; }

bool isKnownFormat(Format format) {
  switch (format) {
    case Format::R8Unorm:
    case Format::R16Float:
    case Format::RGBA8Unorm:
    case Format::RGBA16Float:
    case Format::D32Float:
      return true;
  }
  return false;
}

bool isKnownOp(Op op) {
  switch (op) {
    case Op::Shadow:
    case Op::Prepass:
    case Op::AO:
    case Op::AODenoise:
    case Op::SkyOpaque:
    case Op::Scatter:
    case Op::ScatterComposite:
    case Op::BloomDown:
    case Op::BloomUp:
    case Op::ToneMap:
    case Op::FXAA:
      return true;
  }
  return false;
}

[[noreturn]] void fail(const std::string& message) { throw std::invalid_argument("render graph: " + message); }

std::string resourceLabel(const Resource& resource) {
  return "'" + resource.desc.name + "' (" + std::to_string(resource.id.value) + ")";
}

std::string passLabel(const Pass& pass) {
  return "'" + pass.desc.name + "' (" + std::to_string(pass.id.value) + ")";
}

void appendJsonString(std::ostringstream& output, std::string_view value) {
  constexpr char hex[] = "0123456789abcdef";
  output << '\"';
  for (const char raw : value) {
    const auto byte = static_cast<unsigned char>(raw);
    switch (byte) {
      case '\"': output << "\\\""; break;
      case '\\': output << "\\\\"; break;
      case '\b': output << "\\b"; break;
      case '\f': output << "\\f"; break;
      case '\n': output << "\\n"; break;
      case '\r': output << "\\r"; break;
      case '\t': output << "\\t"; break;
      default:
        if (byte < 0x20U) {
          output << "\\u00" << hex[byte >> 4U] << hex[byte & 0x0fU];
        } else {
          output << raw;
        }
        break;
    }
  }
  output << '\"';
}

void appendUsageJson(std::ostringstream& output, Usage usage) {
  output << '[';
  bool first = true;
  const auto append = [&](Usage flag, std::string_view name) {
    if (hasUsage(usage, flag)) {
      if (!first) {
        output << ',';
      }
      first = false;
      appendJsonString(output, name);
    }
  };
  append(Usage::Sampled, "sampled");
  append(Usage::ColorAttachment, "color-attachment");
  append(Usage::DepthAttachment, "depth-attachment");
  append(Usage::TransferSource, "transfer-source");
  append(Usage::TransferDestination, "transfer-destination");
  output << ']';
}

void validateResource(const Resource& resource) {
  const auto& desc = resource.desc;
  if (desc.name.empty()) {
    fail("resource " + std::to_string(resource.id.value) + " has an empty name");
  }
  if (desc.extent.width == 0 || desc.extent.height == 0) {
    fail("resource " + resourceLabel(resource) + " has a zero extent");
  }
  if (!isKnownFormat(desc.format)) {
    fail("resource " + resourceLabel(resource) + " has an unknown format");
  }
  const auto usageBits = static_cast<std::uint8_t>(desc.usage);
  if ((usageBits & static_cast<std::uint8_t>(~kKnownUsageBits)) != 0U) {
    fail("resource " + resourceLabel(resource) + " declares unknown usage bits");
  }
  if (desc.usage == Usage::None) {
    fail("resource " + resourceLabel(resource) + " has no declared usage");
  }
  if (isDepthFormat(desc.format) && hasUsage(desc.usage, Usage::ColorAttachment)) {
    fail("depth resource " + resourceLabel(resource) + " cannot be a color attachment");
  }
  if (!isDepthFormat(desc.format) && hasUsage(desc.usage, Usage::DepthAttachment)) {
    fail("color resource " + resourceLabel(resource) + " cannot be a depth attachment");
  }
  if (desc.format == Format::D32Float && desc.transfer != Transfer::Data) {
    fail("depth resource " + resourceLabel(resource) + " must use data transfer semantics");
  }
  if (desc.transfer == Transfer::SRGB && desc.format != Format::RGBA8Unorm) {
    fail("sRGB transfer is only valid for RGBA8Unorm resource " + resourceLabel(resource));
  }
  if (desc.transfer != Transfer::Data && desc.transfer != Transfer::Linear && desc.transfer != Transfer::SRGB) {
    fail("resource " + resourceLabel(resource) + " has an unknown transfer function");
  }
}

}  // namespace

ResourceId Graph::addResource(ResourceDesc desc) {
  if (resources_.size() >= ResourceId::invalidValue) {
    throw std::length_error("render graph: resource ID space exhausted");
  }
  const ResourceId id{static_cast<std::uint32_t>(resources_.size())};
  resources_.push_back(Resource{id, std::move(desc)});
  return id;
}

PassId Graph::addPass(PassDesc desc) {
  if (passes_.size() >= PassId::invalidValue) {
    throw std::length_error("render graph: pass ID space exhausted");
  }
  const PassId id{static_cast<std::uint32_t>(passes_.size())};
  passes_.push_back(Pass{id, std::move(desc)});
  return id;
}

const Resource& Graph::resource(ResourceId id) const {
  if (!id.valid() || id.value >= resources_.size()) {
    throw std::out_of_range("render graph: resource ID is out of range");
  }
  return resources_[id.value];
}

const Pass& Graph::pass(PassId id) const {
  if (!id.valid() || id.value >= passes_.size()) {
    throw std::out_of_range("render graph: pass ID is out of range");
  }
  return passes_[id.value];
}

ExecutionPlan Graph::compile() const {
  std::set<std::string> resourceNames;
  for (const auto& resource : resources_) {
    validateResource(resource);
    if (!resourceNames.insert(resource.desc.name).second) {
      fail("duplicate resource name '" + resource.desc.name + "'");
    }
  }

  std::set<std::string> passNames;
  for (const auto& pass : passes_) {
    if (pass.desc.name.empty()) {
      fail("pass " + std::to_string(pass.id.value) + " has an empty name");
    }
    if (!passNames.insert(pass.desc.name).second) {
      fail("duplicate pass name '" + pass.desc.name + "'");
    }
    if (!isKnownOp(pass.desc.op)) {
      fail("pass " + passLabel(pass) + " has an unknown operation");
    }
    if (pass.desc.writes.empty()) {
      fail("pass " + passLabel(pass) + " has no output");
    }
  }

  std::vector<PassId> producer(resources_.size(), PassId{});
  std::vector<bool> hasProducer(resources_.size(), false);
  for (const auto& pass : passes_) {
    std::set<std::uint32_t> writtenInPass;
    for (const auto& write : pass.desc.writes) {
      if (!write.resource.valid() || write.resource.value >= resources_.size()) {
        fail("pass " + passLabel(pass) + " writes an unknown resource ID");
      }
      const auto& resource = resources_[write.resource.value];
      if (!writtenInPass.insert(write.resource.value).second) {
        fail("pass " + passLabel(pass) + " declares multiple writes to resource " + resourceLabel(resource));
      }
      const bool colorWrite = write.access == WriteAccess::ColorAttachment;
      if (colorWrite && !hasUsage(resource.desc.usage, Usage::ColorAttachment)) {
        fail("pass " + passLabel(pass) + " writes resource " + resourceLabel(resource) +
             " as color without color-attachment usage");
      }
      if (!colorWrite && write.access != WriteAccess::DepthAttachment) {
        fail("pass " + passLabel(pass) + " uses an unknown write access");
      }
      if (!colorWrite && !hasUsage(resource.desc.usage, Usage::DepthAttachment)) {
        fail("pass " + passLabel(pass) + " writes resource " + resourceLabel(resource) +
             " as depth without depth-attachment usage");
      }
      if (colorWrite == isDepthFormat(resource.desc.format)) {
        fail("pass " + passLabel(pass) + " has a format/access mismatch for resource " + resourceLabel(resource));
      }
      if (hasProducer[write.resource.value]) {
        fail("resource " + resourceLabel(resource) + " has conflicting writers " +
             passLabel(passes_[producer[write.resource.value].value]) + " and " + passLabel(pass));
      }
      producer[write.resource.value] = pass.id;
      hasProducer[write.resource.value] = true;
    }
  }

  ExecutionPlan result;
  result.dependencies.resize(passes_.size());
  std::vector<std::set<std::uint32_t>> outgoing(passes_.size());
  std::vector<std::size_t> indegree(passes_.size(), 0);
  const auto addDependency = [&](PassId from, PassId to) {
    if (from == to) {
      fail("pass " + passLabel(passes_[to.value]) + " depends on itself");
    }
    if (outgoing[from.value].insert(to.value).second) {
      ++indegree[to.value];
      result.dependencies[to.value].push_back(from);
    }
  };

  for (const auto& pass : passes_) {
    std::set<std::uint32_t> usedInPass;
    std::optional<Extent2D> attachmentExtent;
    const auto checkAttachmentExtent = [&](const Resource& resource) {
      if (attachmentExtent && (attachmentExtent->width != resource.desc.extent.width ||
                               attachmentExtent->height != resource.desc.extent.height)) {
        fail("pass " + passLabel(pass) + " has attachment extent mismatch at resource " +
             resourceLabel(resource));
      }
      attachmentExtent = resource.desc.extent;
    };

    for (const auto& read : pass.desc.reads) {
      if (!read.resource.valid() || read.resource.value >= resources_.size()) {
        fail("pass " + passLabel(pass) + " reads an unknown resource ID");
      }
      const auto& resource = resources_[read.resource.value];
      if (!usedInPass.insert(read.resource.value).second) {
        fail("pass " + passLabel(pass) + " uses resource " + resourceLabel(resource) +
             " more than once");
      }
      if (read.access == ReadAccess::Sampled) {
        if (!hasUsage(resource.desc.usage, Usage::Sampled)) {
          fail("pass " + passLabel(pass) + " samples resource " + resourceLabel(resource) +
               " without sampled usage");
        }
      } else if (read.access == ReadAccess::ColorAttachment) {
        if (!hasUsage(resource.desc.usage, Usage::ColorAttachment) || isDepthFormat(resource.desc.format)) {
          fail("pass " + passLabel(pass) + " loads resource " + resourceLabel(resource) +
               " as an incompatible color attachment");
        }
        checkAttachmentExtent(resource);
      } else if (read.access == ReadAccess::DepthAttachment) {
        if (!hasUsage(resource.desc.usage, Usage::DepthAttachment) || !isDepthFormat(resource.desc.format)) {
          fail("pass " + passLabel(pass) + " loads resource " + resourceLabel(resource) +
               " as an incompatible depth attachment");
        }
        checkAttachmentExtent(resource);
      } else {
        fail("pass " + passLabel(pass) + " uses an unknown read access");
      }
      if (hasProducer[read.resource.value]) {
        const PassId source = producer[read.resource.value];
        if (source == pass.id) {
          fail("pass " + passLabel(pass) + " reads and writes resource " + resourceLabel(resource));
        }
        addDependency(source, pass.id);
      } else if (!resource.desc.external) {
        fail("pass " + passLabel(pass) + " reads resource " + resourceLabel(resource) +
             " without a producer or external import");
      }
    }

    for (const auto& write : pass.desc.writes) {
      const auto& resource = resources_[write.resource.value];
      if (!usedInPass.insert(write.resource.value).second) {
        fail("pass " + passLabel(pass) + " reads and writes resource " + resourceLabel(resource));
      }
      checkAttachmentExtent(resource);
    }

    std::set<std::uint32_t> explicitDependencies;
    for (const PassId dependency : pass.desc.after) {
      if (!dependency.valid() || dependency.value >= passes_.size()) {
        fail("pass " + passLabel(pass) + " depends on an unknown pass ID");
      }
      if (!explicitDependencies.insert(dependency.value).second) {
        fail("pass " + passLabel(pass) + " repeats an explicit dependency");
      }
      addDependency(dependency, pass.id);
    }
  }

  std::priority_queue<std::uint32_t, std::vector<std::uint32_t>, std::greater<>> ready;
  for (std::uint32_t i = 0; i < passes_.size(); ++i) {
    if (indegree[i] == 0) {
      ready.push(i);
    }
  }
  while (!ready.empty()) {
    const std::uint32_t index = ready.top();
    ready.pop();
    result.order.push_back(PassId{index});
    for (const std::uint32_t next : outgoing[index]) {
      if (--indegree[next] == 0) {
        ready.push(next);
      }
    }
  }
  if (result.order.size() != passes_.size()) {
    std::string cyclePasses;
    for (std::uint32_t i = 0; i < passes_.size(); ++i) {
      if (indegree[i] != 0) {
        if (!cyclePasses.empty()) {
          cyclePasses += ", ";
        }
        cyclePasses += passLabel(passes_[i]);
      }
    }
    fail("dependency cycle among " + cyclePasses);
  }

  std::ostringstream dump;
  dump << "{\"passes\":[";
  for (std::size_t orderIndex = 0; orderIndex < result.order.size(); ++orderIndex) {
    if (orderIndex != 0) {
      dump << ',';
    }
    const auto& pass = passes_[result.order[orderIndex].value];
    dump << "{\"label\":";
    appendJsonString(dump, pass.desc.name);
    dump << ",\"op\":";
    appendJsonString(dump, toString(pass.desc.op));
    dump << ",\"reads\":[";
    for (std::size_t i = 0; i < pass.desc.reads.size(); ++i) {
      if (i != 0) {
        dump << ',';
      }
      const auto& read = pass.desc.reads[i];
      dump << "{\"resource\":" << read.resource.value << ",\"access\":";
      appendJsonString(dump, toString(read.access));
      dump << '}';
    }
    dump << "],\"writes\":[";
    for (std::size_t i = 0; i < pass.desc.writes.size(); ++i) {
      if (i != 0) {
        dump << ',';
      }
      const auto& write = pass.desc.writes[i];
      dump << "{\"resource\":" << write.resource.value << ",\"access\":";
      appendJsonString(dump, toString(write.access));
      dump << '}';
    }
    dump << "]}";
  }
  dump << "],\"resources\":[";
  for (std::size_t i = 0; i < resources_.size(); ++i) {
    if (i != 0) {
      dump << ',';
    }
    const auto& resource = resources_[i];
    dump << "{\"id\":" << resource.id.value << ",\"name\":";
    appendJsonString(dump, resource.desc.name);
    dump << ",\"extent\":[" << resource.desc.extent.width << ',' << resource.desc.extent.height
         << "],\"format\":";
    appendJsonString(dump, toString(resource.desc.format));
    dump << ",\"transfer\":";
    appendJsonString(dump, toString(resource.desc.transfer));
    dump << ",\"usage\":";
    appendUsageJson(dump, resource.desc.usage);
    dump << '}';
  }
  dump << "]}";
  result.dumpText = dump.str();
  return result;
}

std::string_view toString(Format value) {
  switch (value) {
    case Format::R8Unorm: return "R8_UNORM";
    case Format::R16Float: return "R16_SFLOAT";
    case Format::RGBA8Unorm: return "RGBA8_UNORM";
    case Format::RGBA16Float: return "RGBA16_SFLOAT";
    case Format::D32Float: return "D32_SFLOAT";
  }
  return "unknown-format";
}

std::string_view toString(Transfer value) {
  switch (value) {
    case Transfer::Data: return "data";
    case Transfer::Linear: return "linear";
    case Transfer::SRGB: return "srgb-encoded";
  }
  return "unknown-transfer";
}

std::string_view toString(Usage value) {
  switch (value) {
    case Usage::None: return "none";
    case Usage::Sampled: return "sampled";
    case Usage::ColorAttachment: return "color-attachment";
    case Usage::DepthAttachment: return "depth-attachment";
    case Usage::TransferSource: return "transfer-source";
    case Usage::TransferDestination: return "transfer-destination";
  }
  return "combined-usage";
}

std::string_view toString(Op value) {
  switch (value) {
    case Op::Shadow: return "shadow";
    case Op::Prepass: return "prepass";
    case Op::AO: return "ao";
    case Op::AODenoise: return "ao-denoise";
    case Op::SkyOpaque: return "sky-opaque";
    case Op::Scatter: return "scatter";
    case Op::ScatterComposite: return "scatter-composite";
    case Op::BloomDown: return "bloom-down";
    case Op::BloomUp: return "bloom-up";
    case Op::ToneMap: return "tone-map";
    case Op::FXAA: return "fxaa";
  }
  return "unknown-op";
}

std::string_view toString(ReadAccess value) {
  switch (value) {
    case ReadAccess::Sampled: return "sampled";
    case ReadAccess::ColorAttachment: return "color-load";
    case ReadAccess::DepthAttachment: return "depth-load";
  }
  return "unknown-read";
}

std::string_view toString(WriteAccess value) {
  switch (value) {
    case WriteAccess::ColorAttachment: return "color-attachment";
    case WriteAccess::DepthAttachment: return "depth-attachment";
  }
  return "unknown-write";
}

}  // namespace wyrm::render3d::graph
