#pragma once

#include <vulkan/vulkan.h>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace wyrm::render3d::detail {

// One helper belongs to one renderer frame slot. The caller must wait for that
// slot before beginFrame(), and before reading results from its latest submit.
class GpuTimings final {
 public:
  GpuTimings(VkPhysicalDevice physicalDevice, VkDevice device,
             std::uint32_t graphicsQueueFamily)
      : device_(device) {
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(physicalDevice, &properties);
    timestampPeriodMs_ = static_cast<double>(properties.limits.timestampPeriod) * 1.0e-6;

    std::uint32_t familyCount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(physicalDevice, &familyCount, nullptr);
    std::vector<VkQueueFamilyProperties> families(familyCount);
    vkGetPhysicalDeviceQueueFamilyProperties(physicalDevice, &familyCount, families.data());
    timestampValidBits_ = families[graphicsQueueFamily].timestampValidBits;
  }

  GpuTimings(const GpuTimings&) = delete;
  GpuTimings& operator=(const GpuTimings&) = delete;

  ~GpuTimings() {
    if (queryPool_ != VK_NULL_HANDLE) vkDestroyQueryPool(device_, queryPool_, nullptr);
  }

  [[nodiscard]] bool supported() const noexcept { return timestampValidBits_ != 0; }

  // Resets the slot's pool in this command buffer and writes the initial boundary.
  // Exactly one endPass() must follow for each pass in the frame.
  [[nodiscard]] bool beginFrame(VkCommandBuffer commandBuffer, std::size_t passCount) noexcept {
    queryCount_ = 0;
    nextQuery_ = 0;
    const auto queryCount = static_cast<std::uint32_t>(passCount + 1);
    if (queryCount > queryCapacity_ && !growPool(queryCount)) return false;

    vkCmdResetQueryPool(commandBuffer, queryPool_, 0, queryCount);
    vkCmdWriteTimestamp2(commandBuffer, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, queryPool_, 0);
    queryCount_ = queryCount;
    nextQuery_ = 1;
    return true;
  }

  // Writes the boundary after the next pass, without retaining any pass labels.
  void endPass(VkCommandBuffer commandBuffer) noexcept {
    vkCmdWriteTimestamp2(commandBuffer, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, queryPool_,
                         nextQuery_++);
  }

  // Call only after the owning slot's submitted work has completed. The returned
  // durations correspond to pass order; names remain with the caller's live plan.
  [[nodiscard]] std::vector<double> read() const {
    if (queryCount_ == 0) return {};
    std::vector<std::uint64_t> queries(queryCount_);
    const VkResult result = vkGetQueryPoolResults(
        device_, queryPool_, 0, queryCount_, queries.size() * sizeof(std::uint64_t),
        queries.data(), sizeof(std::uint64_t), VK_QUERY_RESULT_64_BIT);
    if (result != VK_SUCCESS) return {};

    std::vector<double> durations;
    durations.reserve(queryCount_ - 1);
    for (std::size_t i = 1; i < queries.size(); ++i) {
      std::uint64_t delta = queries[i] - queries[i - 1];
      if (timestampValidBits_ < 64) {
        delta &= (std::uint64_t{1} << timestampValidBits_) - 1;
      }
      durations.push_back(static_cast<double>(delta) * timestampPeriodMs_);
    }
    return durations;
  }

 private:
  [[nodiscard]] bool growPool(std::uint32_t queryCount) noexcept {
    VkQueryPoolCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
    info.queryType = VK_QUERY_TYPE_TIMESTAMP;
    info.queryCount = queryCount;

    VkQueryPool replacement = VK_NULL_HANDLE;
    if (vkCreateQueryPool(device_, &info, nullptr, &replacement) != VK_SUCCESS ||
        replacement == VK_NULL_HANDLE) {
      return false;
    }
    if (queryPool_ != VK_NULL_HANDLE) vkDestroyQueryPool(device_, queryPool_, nullptr);
    queryPool_ = replacement;
    queryCapacity_ = queryCount;
    return true;
  }

  VkDevice device_ = VK_NULL_HANDLE;
  VkQueryPool queryPool_ = VK_NULL_HANDLE;
  std::uint32_t queryCapacity_ = 0;
  std::uint32_t timestampValidBits_ = 0;
  double timestampPeriodMs_ = 0.0;
  std::uint32_t queryCount_ = 0;
  std::uint32_t nextQuery_ = 0;
};

}  // namespace wyrm::render3d::detail
