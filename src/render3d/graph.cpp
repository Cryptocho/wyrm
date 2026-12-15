#include "graph.hpp"

#include <cstdint>
#include <optional>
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
  result.order.reserve(passes_.size());
  for (const auto& pass : passes_) {
    result.order.push_back(pass.id);
  }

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
        if (source.value > pass.id.value) {
          fail("pass " + passLabel(pass) + " reads resource " + resourceLabel(resource) +
               " before producer " + passLabel(passes_[source.value]));
        }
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
  }

  return result;
}

std::string Graph::dump() const {
  std::ostringstream dump;
  const auto appendResource = [&](ResourceId id) {
    if (!id.valid() || id.value >= resources_.size()) {
      dump << "<invalid resource>";
      return;
    }
    const auto& resource = resources_[id.value];
    dump << resource.desc.name << '[' << resource.desc.extent.width << 'x'
         << resource.desc.extent.height << ' ' << toString(resource.desc.format) << ']';
  };
  for (std::size_t passIndex = 0; passIndex < passes_.size(); ++passIndex) {
    if (passIndex != 0) {
      dump << '\n';
    }
    const auto& pass = passes_[passIndex];
    dump << pass.desc.name << ':';
    if (pass.desc.op == Op::BloomDown || pass.desc.op == Op::BloomUp) {
      dump << " level " << pass.desc.level << ':';
    }
    dump << ' ';
    if (pass.desc.reads.empty()) {
      dump << "(no inputs)";
    } else {
      for (std::size_t i = 0; i < pass.desc.reads.size(); ++i) {
        if (i != 0) {
          dump << ", ";
        }
        appendResource(pass.desc.reads[i].resource);
      }
    }
    dump << " -> ";
    if (pass.desc.writes.empty()) {
      dump << "(no outputs)";
    } else {
      for (std::size_t i = 0; i < pass.desc.writes.size(); ++i) {
        if (i != 0) {
          dump << ", ";
        }
        appendResource(pass.desc.writes[i].resource);
      }
    }
  }
  return dump.str();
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

}  // namespace wyrm::render3d::graph
