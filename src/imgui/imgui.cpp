#include <wyrm/imgui.hpp>

#include <wyrm/core/input.hpp>
#include <wyrm/graphics/device.hpp>
#include <wyrm/platform/window.hpp>

#include "graphics/device_access.hpp"
#include "input_transitions.hpp"

#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_impl_vulkan.h>
#include <lvk/LVK.h>
#include <vulkan/vulkan.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>

namespace wyrm::imgui {
namespace {

struct KeyBinding final {
  core::Key source;
  ImGuiKey destination;
};

constexpr std::array keyBindings{
    KeyBinding{core::Key::A, ImGuiKey_A},
    KeyBinding{core::Key::B, ImGuiKey_B},
    KeyBinding{core::Key::C, ImGuiKey_C},
    KeyBinding{core::Key::D, ImGuiKey_D},
    KeyBinding{core::Key::E, ImGuiKey_E},
    KeyBinding{core::Key::F, ImGuiKey_F},
    KeyBinding{core::Key::G, ImGuiKey_G},
    KeyBinding{core::Key::H, ImGuiKey_H},
    KeyBinding{core::Key::I, ImGuiKey_I},
    KeyBinding{core::Key::J, ImGuiKey_J},
    KeyBinding{core::Key::K, ImGuiKey_K},
    KeyBinding{core::Key::L, ImGuiKey_L},
    KeyBinding{core::Key::M, ImGuiKey_M},
    KeyBinding{core::Key::N, ImGuiKey_N},
    KeyBinding{core::Key::O, ImGuiKey_O},
    KeyBinding{core::Key::P, ImGuiKey_P},
    KeyBinding{core::Key::Q, ImGuiKey_Q},
    KeyBinding{core::Key::R, ImGuiKey_R},
    KeyBinding{core::Key::S, ImGuiKey_S},
    KeyBinding{core::Key::T, ImGuiKey_T},
    KeyBinding{core::Key::U, ImGuiKey_U},
    KeyBinding{core::Key::V, ImGuiKey_V},
    KeyBinding{core::Key::W, ImGuiKey_W},
    KeyBinding{core::Key::X, ImGuiKey_X},
    KeyBinding{core::Key::Y, ImGuiKey_Y},
    KeyBinding{core::Key::Z, ImGuiKey_Z},
    KeyBinding{core::Key::Num0, ImGuiKey_0},
    KeyBinding{core::Key::Num1, ImGuiKey_1},
    KeyBinding{core::Key::Num2, ImGuiKey_2},
    KeyBinding{core::Key::Num3, ImGuiKey_3},
    KeyBinding{core::Key::Num4, ImGuiKey_4},
    KeyBinding{core::Key::Num5, ImGuiKey_5},
    KeyBinding{core::Key::Num6, ImGuiKey_6},
    KeyBinding{core::Key::Num7, ImGuiKey_7},
    KeyBinding{core::Key::Num8, ImGuiKey_8},
    KeyBinding{core::Key::Num9, ImGuiKey_9},
    KeyBinding{core::Key::F1, ImGuiKey_F1},
    KeyBinding{core::Key::F2, ImGuiKey_F2},
    KeyBinding{core::Key::F3, ImGuiKey_F3},
    KeyBinding{core::Key::F4, ImGuiKey_F4},
    KeyBinding{core::Key::F5, ImGuiKey_F5},
    KeyBinding{core::Key::F6, ImGuiKey_F6},
    KeyBinding{core::Key::F7, ImGuiKey_F7},
    KeyBinding{core::Key::F8, ImGuiKey_F8},
    KeyBinding{core::Key::F9, ImGuiKey_F9},
    KeyBinding{core::Key::F10, ImGuiKey_F10},
    KeyBinding{core::Key::F11, ImGuiKey_F11},
    KeyBinding{core::Key::F12, ImGuiKey_F12},
    KeyBinding{core::Key::Space, ImGuiKey_Space},
    KeyBinding{core::Key::Enter, ImGuiKey_Enter},
    KeyBinding{core::Key::Escape, ImGuiKey_Escape},
    KeyBinding{core::Key::Tab, ImGuiKey_Tab},
    KeyBinding{core::Key::Backspace, ImGuiKey_Backspace},
    KeyBinding{core::Key::Delete, ImGuiKey_Delete},
    KeyBinding{core::Key::Insert, ImGuiKey_Insert},
    KeyBinding{core::Key::Home, ImGuiKey_Home},
    KeyBinding{core::Key::End, ImGuiKey_End},
    KeyBinding{core::Key::PageUp, ImGuiKey_PageUp},
    KeyBinding{core::Key::PageDown, ImGuiKey_PageDown},
    KeyBinding{core::Key::Left, ImGuiKey_LeftArrow},
    KeyBinding{core::Key::Right, ImGuiKey_RightArrow},
    KeyBinding{core::Key::Up, ImGuiKey_UpArrow},
    KeyBinding{core::Key::Down, ImGuiKey_DownArrow},
    KeyBinding{core::Key::LeftShift, ImGuiKey_LeftShift},
    KeyBinding{core::Key::RightShift, ImGuiKey_RightShift},
    KeyBinding{core::Key::LeftControl, ImGuiKey_LeftCtrl},
    KeyBinding{core::Key::RightControl, ImGuiKey_RightCtrl},
    KeyBinding{core::Key::LeftAlt, ImGuiKey_LeftAlt},
    KeyBinding{core::Key::RightAlt, ImGuiKey_RightAlt},
    KeyBinding{core::Key::LeftSuper, ImGuiKey_LeftSuper},
    KeyBinding{core::Key::RightSuper, ImGuiKey_RightSuper},
    KeyBinding{core::Key::Menu, ImGuiKey_Menu},
    KeyBinding{core::Key::CapsLock, ImGuiKey_CapsLock},
    KeyBinding{core::Key::ScrollLock, ImGuiKey_ScrollLock},
    KeyBinding{core::Key::NumLock, ImGuiKey_NumLock},
    KeyBinding{core::Key::PrintScreen, ImGuiKey_PrintScreen},
    KeyBinding{core::Key::Pause, ImGuiKey_Pause},
    KeyBinding{core::Key::Apostrophe, ImGuiKey_Apostrophe},
    KeyBinding{core::Key::Comma, ImGuiKey_Comma},
    KeyBinding{core::Key::Minus, ImGuiKey_Minus},
    KeyBinding{core::Key::Period, ImGuiKey_Period},
    KeyBinding{core::Key::Slash, ImGuiKey_Slash},
    KeyBinding{core::Key::Semicolon, ImGuiKey_Semicolon},
    KeyBinding{core::Key::Equal, ImGuiKey_Equal},
    KeyBinding{core::Key::LeftBracket, ImGuiKey_LeftBracket},
    KeyBinding{core::Key::Backslash, ImGuiKey_Backslash},
    KeyBinding{core::Key::RightBracket, ImGuiKey_RightBracket},
    KeyBinding{core::Key::GraveAccent, ImGuiKey_GraveAccent},
    KeyBinding{core::Key::Keypad0, ImGuiKey_Keypad0},
    KeyBinding{core::Key::Keypad1, ImGuiKey_Keypad1},
    KeyBinding{core::Key::Keypad2, ImGuiKey_Keypad2},
    KeyBinding{core::Key::Keypad3, ImGuiKey_Keypad3},
    KeyBinding{core::Key::Keypad4, ImGuiKey_Keypad4},
    KeyBinding{core::Key::Keypad5, ImGuiKey_Keypad5},
    KeyBinding{core::Key::Keypad6, ImGuiKey_Keypad6},
    KeyBinding{core::Key::Keypad7, ImGuiKey_Keypad7},
    KeyBinding{core::Key::Keypad8, ImGuiKey_Keypad8},
    KeyBinding{core::Key::Keypad9, ImGuiKey_Keypad9},
    KeyBinding{core::Key::KeypadDecimal, ImGuiKey_KeypadDecimal},
    KeyBinding{core::Key::KeypadDivide, ImGuiKey_KeypadDivide},
    KeyBinding{core::Key::KeypadMultiply, ImGuiKey_KeypadMultiply},
    KeyBinding{core::Key::KeypadSubtract, ImGuiKey_KeypadSubtract},
    KeyBinding{core::Key::KeypadAdd, ImGuiKey_KeypadAdd},
    KeyBinding{core::Key::KeypadEnter, ImGuiKey_KeypadEnter},
    KeyBinding{core::Key::KeypadEqual, ImGuiKey_KeypadEqual},
};

class CurrentContext final {
 public:
  explicit CurrentContext(ImGuiContext* context) : previous_(ImGui::GetCurrentContext()) {
    ImGui::SetCurrentContext(context);
  }
  ~CurrentContext() { ImGui::SetCurrentContext(previous_); }

  CurrentContext(const CurrentContext&) = delete;
  CurrentContext& operator=(const CurrentContext&) = delete;

 private:
  ImGuiContext* previous_;
};

void sendKeyEvents(ImGuiIO& io, const core::InputState& input,
                   std::array<bool, static_cast<std::size_t>(core::Key::Count)>& previousKeys) {
  const bool ctrl = input.keyDown(core::Key::LeftControl) || input.keyDown(core::Key::RightControl);
  const bool shift = input.keyDown(core::Key::LeftShift) || input.keyDown(core::Key::RightShift);
  const bool alt = input.keyDown(core::Key::LeftAlt) || input.keyDown(core::Key::RightAlt);
  const bool super = input.keyDown(core::Key::LeftSuper) || input.keyDown(core::Key::RightSuper);
  io.AddKeyEvent(ImGuiMod_Ctrl, ctrl);
  io.AddKeyEvent(ImGuiMod_Shift, shift);
  io.AddKeyEvent(ImGuiMod_Alt, alt);
  io.AddKeyEvent(ImGuiMod_Super, super);

  for (const KeyBinding& binding : keyBindings) {
    const auto index = static_cast<std::size_t>(binding.source);
    detail::emitInputTransitions(input.keyPressed(binding.source), input.keyReleased(binding.source),
                                 input.keyDown(binding.source), previousKeys[index],
                                 [&io, &binding](bool down) {
                                   io.AddKeyEvent(binding.destination, down);
                                 });
  }
}

void sendMouseEvents(ImGuiIO& io, const core::InputState& input,
                     std::array<bool, static_cast<std::size_t>(core::MouseButton::Count)>& previousButtons) {
  constexpr std::array bindings{
      std::pair{core::MouseButton::Left, 0},
      std::pair{core::MouseButton::Right, 1},
      std::pair{core::MouseButton::Middle, 2},
      std::pair{core::MouseButton::Button4, 3},
      std::pair{core::MouseButton::Button5, 4},
  };
  for (const auto& [source, destination] : bindings) {
    const auto index = static_cast<std::size_t>(source);
    detail::emitInputTransitions(input.mousePressed(source), input.mouseReleased(source),
                                 input.mouseDown(source), previousButtons[index],
                                 [&io, destination](bool down) {
                                   io.AddMouseButtonEvent(destination, down);
                                 });
  }
}

void clearImGuiKeyOwners() {
  for (int key = ImGuiKey_NamedKey_BEGIN; key < ImGuiKey_NamedKey_END; ++key) {
    ImGui::SetKeyOwner(static_cast<ImGuiKey>(key), ImGuiKeyOwner_NoOwner);
  }
}

}  // namespace

struct Overlay::Impl final {
  explicit Impl(graphics::Device& owner, const std::filesystem::path& userFontPath,
                float pixelHeight, long collectionIndex,
                bool useUserFont)
      : device(&owner) {
    if (useUserFont && (!std::isfinite(pixelHeight) || pixelHeight <= 0.0f)) {
      throw std::invalid_argument("ImGui user font pixel height must be finite and positive");
    }
    if (useUserFont && (collectionIndex < 0 || !std::in_range<int>(collectionIndex))) {
      throw std::invalid_argument(
          "ImGui user font collection index must be non-negative and fit in int");
    }
    const auto fontPathUtf8 = userFontPath.u8string();
    const std::string terminatedFontPath(
        reinterpret_cast<const char*>(fontPathUtf8.data()), fontPathUtf8.size());
    if (useUserFont) {
      if (userFontPath.empty()) {
        throw std::invalid_argument("ImGui user font path must not be empty");
      }
      std::error_code error;
      if (!std::filesystem::is_regular_file(userFontPath, error)) {
        const std::string reason = error ? ": " + error.message() : "";
        throw std::runtime_error("ImGui user font is not a regular file: " +
                                 terminatedFontPath + reason);
      }
      const std::uintmax_t fontFileSize = std::filesystem::file_size(userFontPath, error);
      if (error) {
        throw std::runtime_error("could not read ImGui user font size for " +
                                 terminatedFontPath + ": " + error.message());
      }
      if (fontFileSize <= 100) {
        throw std::runtime_error("ImGui user font is too small to be a TTF/OTF file: " +
                                 terminatedFontPath);
      }
    }

    ImGuiContext* previousContext = ImGui::GetCurrentContext();
    context = ImGui::CreateContext();
    try {
      ImGui::SetCurrentContext(context);
      ImGuiIO& io = ImGui::GetIO();
      io.IniFilename = nullptr;
      io.LogFilename = nullptr;

      ImGui_ImplVulkan_InitInfo initInfo{};
      initInfo.ApiVersion = VK_API_VERSION_1_3;
      initInfo.Instance = graphics::vkInstance(*device);
      initInfo.PhysicalDevice = graphics::physicalDevice(*device);
      initInfo.Device = graphics::vkDevice(*device);
      initInfo.QueueFamily = graphics::graphicsQueueFamilyIndex(*device);
      initInfo.Queue = graphics::graphicsQueue(*device);
      initInfo.DescriptorPoolSize = 64;
      const std::uint32_t imageCount = std::max(2u, graphics::frameSlotCount(*device));
      initInfo.MinImageCount = imageCount;
      initInfo.ImageCount = imageCount;
      initInfo.UseDynamicRendering = true;
      initInfo.PipelineInfoMain.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
#ifdef IMGUI_IMPL_VULKAN_HAS_DYNAMIC_RENDERING
      VkFormat colorFormat = graphics::colorImageFormat(*device);
      initInfo.PipelineInfoMain.PipelineRenderingCreateInfo.sType =
          VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
      initInfo.PipelineInfoMain.PipelineRenderingCreateInfo.colorAttachmentCount = 1;
      initInfo.PipelineInfoMain.PipelineRenderingCreateInfo.pColorAttachmentFormats = &colorFormat;
#else
      throw std::runtime_error("Dear ImGui Vulkan backend was built without dynamic rendering support");
#endif
      if (!ImGui_ImplVulkan_Init(&initInfo)) {
        if (ImGui::GetIO().BackendRendererUserData) {
          ImGui_ImplVulkan_Shutdown();
        }
        throw std::runtime_error("ImGui_ImplVulkan_Init failed");
      }
      initialized = true;
      ImFont* defaultFont = nullptr;
      if (useUserFont) {
        if ((io.BackendFlags & ImGuiBackendFlags_RendererHasTextures) == 0) {
          throw std::runtime_error(
              "the installed ImGui Vulkan backend does not support dynamic font textures");
        }
        ImFontConfig userFontConfig;
        userFontConfig.Flags |= ImFontFlags_NoLoadError;
        userFontConfig.FontNo = static_cast<decltype(userFontConfig.FontNo)>(collectionIndex);
        defaultFont =
            io.Fonts->AddFontFromFileTTF(terminatedFontPath.c_str(), pixelHeight, &userFontConfig);
        if (!defaultFont) {
          throw std::runtime_error("failed to load ImGui user font: " + terminatedFontPath);
        }
      } else {
        defaultFont = io.Fonts->AddFontDefaultBitmap();
        if (!defaultFont) {
          throw std::runtime_error("failed to add ImGui's built-in bitmap font");
        }
      }
      io.FontDefault = defaultFont;
      ImFontBaked* bakedFont = defaultFont->GetFontBaked(defaultFont->LegacySize, 1.0f);
      if (!bakedFont) {
        throw std::runtime_error("failed to bake ImGui font");
      }
      if (useUserFont) {
        // Warm common inspector glyphs; Chinese is requested from the texture backend only
        // when drawn, rather than preloading the full CJK Unicode range.
        for (unsigned int codepoint = 0x20; codepoint <= 0x7e; ++codepoint) {
          (void)bakedFont->FindGlyph(static_cast<ImWchar>(codepoint));
        }
      } else {
        // Materialize the built-in Basic/Extended Latin repertoire before its one GPU upload.
        // Locking this bitmap font prevents user text from triggering runtime atlas growth.
        const ImWchar* glyphRanges = io.Fonts->GetGlyphRangesDefault();
        for (const ImWchar* range = glyphRanges; range[0] != 0; range += 2) {
          const unsigned int first = range[0];
          const unsigned int last = range[1];
          for (unsigned int codepoint = first; codepoint <= last; ++codepoint) {
            (void)bakedFont->FindGlyph(static_cast<ImWchar>(codepoint));
          }
        }
        defaultFont->Flags |= ImFontFlags_NoLoadGlyphs | ImFontFlags_LockBakedSizes;
      }
      if (!io.Fonts->TexData) {
        throw std::runtime_error("ImGui font did not produce an atlas texture");
      }
      // Upload the initial atlas here; on-demand user-font glyphs are handled by the 1.92
      // Vulkan backend's texture-update path.
      ImGui_ImplVulkan_UpdateTexture(io.Fonts->TexData);
      if (io.Fonts->TexData->Status != ImTextureStatus_OK) {
        throw std::runtime_error("failed to upload ImGui font atlas");
      }
    } catch (...) {
      if (initialized) {
        ImGui_ImplVulkan_Shutdown();
        initialized = false;
      }
      ImGui::DestroyContext(context);
      context = nullptr;
      ImGui::SetCurrentContext(previousContext);
      throw;
    }
    ImGui::SetCurrentContext(previousContext);
  }

  ~Impl() {
    if (!context) {
      return;
    }
    ImGuiContext* previousContext = ImGui::GetCurrentContext();
    ImGui::SetCurrentContext(context);
    if (!lastSubmission.empty()) {
      graphics::context(*device).wait(lastSubmission);
    }
    if (initialized) {
      ImGui_ImplVulkan_Shutdown();
    }
    ImGui::DestroyContext(context);
    ImGui::SetCurrentContext(previousContext == context ? nullptr : previousContext);
  }

  graphics::Device* device;
  ImGuiContext* context = nullptr;
  bool initialized = false;
  bool frameOpen = false;
  bool windowOpen = false;
  bool windowVisible = false;
  bool captureMouse = false;
  bool captureKeyboard = false;
  std::uint64_t frameSerial = 0;
  std::uint64_t lastRenderedFrameSerial = 0;
  bool hasRenderedFrame = false;
  lvk::SubmitHandle lastSubmission{};
  std::array<bool, static_cast<std::size_t>(core::Key::Count)> previousKeys{};
  std::array<bool, static_cast<std::size_t>(core::MouseButton::Count)> previousButtons{};
};

Overlay::Overlay(graphics::Device& device)
    : impl_(std::make_unique<Impl>(device, std::filesystem::path{}, 0.0f, 0, false)) {}

Overlay::Overlay(graphics::Device& device, const std::filesystem::path& userFontPath,
                 float pixelHeight, long collectionIndex)
    : impl_(std::make_unique<Impl>(device, userFontPath, pixelHeight, collectionIndex, true)) {}

Overlay::~Overlay() = default;

void Overlay::processInput(const core::InputState& input) {
  CurrentContext current(impl_->context);
  if (impl_->frameOpen) {
    throw std::logic_error("ImGui Overlay::processInput must run between rendered frames");
  }
  ImGuiIO& io = ImGui::GetIO();
  const glm::vec2 mouse = input.mousePosition();
  if (input.cancelled()) {
    // Drop stale queued events and release ImGui's current state. Fresh state from this same
    // InputState step is then queued normally below (focus may already have returned).
    io.ClearEventsQueue();
    io.ClearInputKeys();
    io.ClearInputMouse();
    ImGui::ClearActiveID();
    clearImGuiKeyOwners();
    impl_->previousKeys.fill(false);
    impl_->previousButtons.fill(false);
    impl_->captureMouse = false;
    impl_->captureKeyboard = false;
  }
  io.AddMousePosEvent(mouse.x, mouse.y);
  io.AddMouseWheelEvent(input.scrollDelta().x, input.scrollDelta().y);
  sendMouseEvents(io, input, impl_->previousButtons);
  sendKeyEvents(io, input, impl_->previousKeys);
  if (!input.textInput().empty()) {
    io.AddInputCharactersUTF8(input.textInput().c_str());
  }
}

void Overlay::beginFrame(core::Extent2D framebufferExtent, float deltaSeconds) {
  CurrentContext current(impl_->context);
  if (impl_->frameOpen) {
    throw std::logic_error("ImGui Overlay::beginFrame called before rendering the prior frame");
  }
  if (framebufferExtent.width == 0 || framebufferExtent.height == 0) {
    throw std::invalid_argument("ImGui frame requires a non-zero framebuffer extent");
  }
  const core::Extent2D targetExtent = graphics::frameSlotExtent(*impl_->device);
  if (framebufferExtent.width != targetExtent.width ||
      framebufferExtent.height != targetExtent.height) {
    throw std::invalid_argument("ImGui framebuffer extent must match the Device color target");
  }

  ImGui_ImplVulkan_NewFrame();
  ImGuiIO& io = ImGui::GetIO();
  io.DisplaySize = ImVec2(static_cast<float>(framebufferExtent.width),
                          static_cast<float>(framebufferExtent.height));
  // InputState's cursor is already expressed in framebuffer pixels by Window::pollEvents().
  // Using a framebuffer-sized display keeps ImGui and the device target in one coordinate space.
  io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
  io.DeltaTime = std::isfinite(deltaSeconds) && deltaSeconds > 0.0f ? deltaSeconds : 1.0f / 60.0f;
  ImGui::NewFrame();
  impl_->frameOpen = true;
  impl_->frameSerial = graphics::frameSerial(*impl_->device);
}

void Overlay::beginFrame(const platform::Window& window, float deltaSeconds) {
  beginFrame(window.framebufferExtent(), deltaSeconds);
}

bool Overlay::capturesMouse() const noexcept { return impl_->captureMouse; }

bool Overlay::capturesKeyboard() const noexcept { return impl_->captureKeyboard; }

bool Overlay::beginWindow(std::string_view title) {
  CurrentContext current(impl_->context);
  if (!impl_->frameOpen || impl_->windowOpen) {
    throw std::logic_error("ImGui Overlay::beginWindow requires an active frame and no active window");
  }
  const std::string terminatedTitle(title);
  impl_->windowVisible = ImGui::Begin(terminatedTitle.c_str());
  impl_->windowOpen = true;
  return impl_->windowVisible;
}

void Overlay::endWindow() {
  CurrentContext current(impl_->context);
  if (!impl_->frameOpen || !impl_->windowOpen) {
    throw std::logic_error("ImGui Overlay::endWindow called without an active window");
  }
  ImGui::End();
  impl_->windowOpen = false;
  impl_->windowVisible = false;
}

void Overlay::text(std::string_view utf8) {
  CurrentContext current(impl_->context);
  if (!impl_->frameOpen || !impl_->windowOpen) {
    throw std::logic_error("ImGui Overlay::text requires an active window");
  }
  if (impl_->windowVisible) {
    if (!utf8.empty()) {
      ImGui::TextUnformatted(utf8.data(), utf8.data() + utf8.size());
    }
  }
}

bool Overlay::button(std::string_view label) {
  CurrentContext current(impl_->context);
  if (!impl_->frameOpen || !impl_->windowOpen) {
    throw std::logic_error("ImGui Overlay::button requires an active window");
  }
  if (!impl_->windowVisible) {
    return false;
  }
  const std::string terminatedLabel(label);
  return ImGui::Button(terminatedLabel.c_str());
}

void Overlay::render() {
  CurrentContext current(impl_->context);
  if (!impl_->frameOpen || impl_->windowOpen) {
    throw std::logic_error("ImGui Overlay::render requires an active frame with all windows ended");
  }
  if (graphics::frameSerial(*impl_->device) != impl_->frameSerial) {
    ImGui::EndFrame();
    impl_->frameOpen = false;
    throw std::logic_error("graphics frame advanced between ImGui Overlay::beginFrame and render");
  }
  if (impl_->hasRenderedFrame && impl_->lastRenderedFrameSerial == impl_->frameSerial) {
    ImGui::EndFrame();
    impl_->frameOpen = false;
    throw std::logic_error("ImGui Overlay may render only once per graphics frame");
  }

  ImGui::Render();
  impl_->frameOpen = false;
  const ImGuiIO& io = ImGui::GetIO();
  impl_->captureMouse = io.WantCaptureMouse;
  impl_->captureKeyboard = io.WantCaptureKeyboard;
  impl_->lastRenderedFrameSerial = impl_->frameSerial;
  impl_->hasRenderedFrame = true;
  ImDrawData* drawData = ImGui::GetDrawData();
  if (!drawData || drawData->TotalVtxCount == 0 || drawData->TotalIdxCount == 0) {
    return;
  }

  lvk::RenderPass renderPass;
  renderPass.color[0].loadOp = lvk::LoadOp_Load;
  renderPass.color[0].storeOp = lvk::StoreOp_Store;
  lvk::Framebuffer framebuffer;
  framebuffer.color[0].texture = graphics::colorTarget(*impl_->device);
  framebuffer.debugName = "wyrm-imgui-color-target";

  lvk::ICommandBuffer& commandBuffer = graphics::context(*impl_->device).acquireCommandBuffer();
  commandBuffer.cmdBeginRendering(renderPass, framebuffer);
  ImGui_ImplVulkan_RenderDrawData(drawData, static_cast<VkCommandBuffer>(commandBuffer));
  commandBuffer.cmdEndRendering();
  impl_->lastSubmission = graphics::submit(*impl_->device, commandBuffer);
}

}  // namespace wyrm::imgui
