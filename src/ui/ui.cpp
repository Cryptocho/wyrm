#define CLAY_IMPLEMENTATION
#include <clay.h>

#include <wyrm/ui.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace wyrm::ui {
namespace {

std::uint16_t pixels(float value) noexcept {
  return static_cast<std::uint16_t>(std::clamp(std::lround(value), 0L, 65535L));
}

Clay_Color clayColor(render2d::Color color) noexcept {
  const auto channel = [](float value) { return std::clamp(value, 0.0f, 1.0f) * 255.0f; };
  return {channel(color.r), channel(color.g), channel(color.b), channel(color.a)};
}

render2d::Color renderColor(Clay_Color color) noexcept {
  return {std::clamp(color.r / 255.0f, 0.0f, 1.0f), std::clamp(color.g / 255.0f, 0.0f, 1.0f),
          std::clamp(color.b / 255.0f, 0.0f, 1.0f), std::clamp(color.a / 255.0f, 0.0f, 1.0f)};
}

Clay_LayoutAlignmentX clayAlignX(Align align) noexcept {
  switch (align) {
    case Align::Center:
      return CLAY_ALIGN_X_CENTER;
    case Align::End:
      return CLAY_ALIGN_X_RIGHT;
    default:
      return CLAY_ALIGN_X_LEFT;
  }
}

Clay_LayoutAlignmentY clayAlignY(Align align) noexcept {
  switch (align) {
    case Align::Center:
      return CLAY_ALIGN_Y_CENTER;
    case Align::End:
      return CLAY_ALIGN_Y_BOTTOM;
    default:
      return CLAY_ALIGN_Y_TOP;
  }
}

Clay_SizingAxis clayAxis(Axis axis) noexcept {
  Clay_SizingAxis result{};
  result.size.minMax = {axis.min, axis.max};
  switch (axis.sizing) {
    case Sizing::Grow:
      result.type = CLAY__SIZING_TYPE_GROW;
      break;
    case Sizing::Fixed:
      result.type = CLAY__SIZING_TYPE_FIXED;
      result.size.minMax = {axis.value, axis.value};
      break;
    case Sizing::Percent:
      result.type = CLAY__SIZING_TYPE_PERCENT;
      result.size.percent = std::clamp(axis.value, 0.0f, 1.0f);
      break;
    default:
      result.type = CLAY__SIZING_TYPE_FIT;
      break;
  }
  return result;
}

Clay_LayoutConfig clayLayout(Size size, Insets padding, float gap, Direction direction, Align alignX,
                             Align alignY) noexcept {
  Clay_LayoutConfig result{};
  result.sizing = {clayAxis(size.width), clayAxis(size.height)};
  result.padding = {pixels(padding.left), pixels(padding.right), pixels(padding.top), pixels(padding.bottom)};
  result.childGap = pixels(gap);
  result.childAlignment = {clayAlignX(alignX), clayAlignY(alignY)};
  result.layoutDirection = direction == Direction::Row ? CLAY_LEFT_TO_RIGHT : CLAY_TOP_TO_BOTTOM;
  return result;
}

Clay_String clayString(std::string_view text) noexcept {
  return {false,
          static_cast<int32_t>(
              std::min<std::size_t>(text.size(), static_cast<std::size_t>(std::numeric_limits<int32_t>::max()))),
          text.data()};
}

std::uint32_t decodeUtf8(std::string_view text, std::size_t offset, std::size_t& next) noexcept {
  const auto first = static_cast<unsigned char>(text[offset]);
  if (first < 0x80) {
    next = offset + 1;
    return first;
  }
  std::size_t count = (first & 0xe0) == 0xc0 ? 2 : (first & 0xf0) == 0xe0 ? 3 : (first & 0xf8) == 0xf0 ? 4 : 1;
  if (count == 1 || offset + count > text.size()) {
    next = offset + 1;
    return first;
  }
  std::uint32_t codepoint = first & (count == 2 ? 0x1f : count == 3 ? 0x0f : 0x07);
  for (std::size_t index = 1; index < count; ++index) {
    const auto continuation = static_cast<unsigned char>(text[offset + index]);
    if ((continuation & 0xc0) != 0x80) {
      next = offset + 1;
      return first;
    }
    codepoint = (codepoint << 6) | (continuation & 0x3f);
  }
  next = offset + count;
  return codepoint;
}

bool isCjk(std::uint32_t codepoint) noexcept {
  return (codepoint >= 0x2e80 && codepoint <= 0x2fff) || (codepoint >= 0x3000 && codepoint <= 0x30ff) ||
         (codepoint >= 0x31f0 && codepoint <= 0x31ff) || (codepoint >= 0x3400 && codepoint <= 0x9fff) ||
         (codepoint >= 0xf900 && codepoint <= 0xfaff) || (codepoint >= 0x20000 && codepoint <= 0x3134f);
}

bool hasCjk(std::string_view text) noexcept {
  for (std::size_t offset = 0; offset < text.size();) {
    std::size_t next = offset;
    if (isCjk(decodeUtf8(text, offset, next))) {
      return true;
    }
    offset = next;
  }
  return false;
}

std::string wrapAtGlyphs(std::string_view text, float maxWidth, float scale, const render2d::Font& font) {
  if (text.empty() || maxWidth <= 0.0f) {
    return std::string(text);
  }
  std::string result;
  std::string line;
  const auto appendLine = [&]() {
    result += line;
    line.clear();
  };
  const auto widthOf = [&](std::string_view value) { return font.measureText(value, scale).x; };
  const auto appendGlyphRun = [&](std::string_view run, auto&& self) -> void {
    if (run.empty()) {
      return;
    }
    if (line.empty() && widthOf(run) > maxWidth) {
      for (std::size_t offset = 0; offset < run.size();) {
        std::size_t next = offset;
        decodeUtf8(run, offset, next);
        const std::string_view glyph = run.substr(offset, next - offset);
        if (!line.empty() && widthOf(line) + widthOf(glyph) > maxWidth) {
          appendLine();
          result.push_back('\n');
        }
        line.append(glyph);
        offset = next;
      }
      return;
    }
    if (!line.empty() && widthOf(line) + widthOf(run) > maxWidth) {
      appendLine();
      result.push_back('\n');
      if (widthOf(run) > maxWidth) {
        self(run, self);
        return;
      }
    }
    line.append(run);
  };

  std::size_t paragraphStart = 0;
  while (paragraphStart < text.size()) {
    const std::size_t newline = text.find('\n', paragraphStart);
    const std::size_t paragraphEnd = newline == std::string_view::npos ? text.size() : newline;
    std::size_t cursor = paragraphStart;
    while (cursor < paragraphEnd) {
      if (text[cursor] == ' ' || text[cursor] == '\t') {
        std::size_t end = cursor + 1;
        while (end < paragraphEnd && (text[end] == ' ' || text[end] == '\t')) {
          ++end;
        }
        const std::string_view spaces = text.substr(cursor, end - cursor);
        if (!line.empty() && widthOf(line) + widthOf(spaces) <= maxWidth) {
          line.append(spaces);
        } else if (!line.empty()) {
          appendLine();
          result.push_back('\n');
        }
        cursor = end;
        continue;
      }
      std::size_t end = cursor;
      while (end < paragraphEnd && text[end] != ' ' && text[end] != '\t') {
        std::size_t next = end;
        decodeUtf8(text, end, next);
        end = next;
      }
      appendGlyphRun(text.substr(cursor, end - cursor), appendGlyphRun);
      cursor = end;
    }
    appendLine();
    if (newline != std::string_view::npos) {
      result.push_back('\n');
      paragraphStart = newline + 1;
    } else {
      break;
    }
  }
  return result;
}

}  // namespace

struct Context::Impl final {
  enum class Kind { Root, Panel, Text, Button, Image };

  struct Node final {
    explicit Node(Kind nodeKind, std::string nodeId) : kind(nodeKind), id(std::move(nodeId)) {}

    Kind kind;
    std::string id;
    std::string text;
    std::string wrappedText;
    PanelStyle panelStyle{};
    TextStyle textStyle{};
    ButtonStyle buttonStyle{};
    ImageStyle imageStyle{};
    render2d::Texture* texture = nullptr;
    std::vector<std::unique_ptr<Node>> children;
    Clay_ElementId clayId{};
    bool hasPublicId = false;
  };

  struct Result final {
    std::string id;
    std::uint32_t clayId = 0;
    Interaction interaction{};
    ElementBounds bounds{};
  };

  explicit Impl(render2d::Font& loadedFont) : font(loadedFont) {
    const std::size_t capacity = static_cast<std::size_t>(Clay_MinMemorySize());
    clayMemory = std::make_unique<std::byte[]>(capacity);
    Clay_Arena arena = Clay_CreateArenaWithCapacityAndMemory(capacity, clayMemory.get());
    clayContext = Clay_Initialize(arena, {1.0f, 1.0f}, makeErrorHandler(this));
    Clay_SetMeasureTextFunction(measureText, this);
  }

  static Clay_ErrorHandler makeErrorHandler(Impl* self) noexcept {
    return {errorHandler, self};
  }

  static void errorHandler(Clay_ErrorData error) {
    auto* self = static_cast<Impl*>(error.userData);
    if (self != nullptr && error.errorText.chars != nullptr) {
      self->layoutError.assign(error.errorText.chars, static_cast<std::size_t>(std::max(error.errorText.length, 0)));
    }
  }

  static Clay_Dimensions measureText(Clay_StringSlice textSlice, Clay_TextElementConfig* config, void* userData) {
    auto& self = *static_cast<Impl*>(userData);
    const std::string_view textView(textSlice.chars != nullptr ? textSlice.chars : "",
                                    static_cast<std::size_t>(std::max(textSlice.length, 0)));
    const float scale = static_cast<float>(config->fontSize) / std::max(self.font.lineHeight(), 1.0f);
    const glm::vec2 measured = self.font.measureText(textView, scale);
    return {measured.x, self.font.lineHeight() * scale};
  }

  Node& append(Node& parent, Kind kind, std::string_view id) {
    std::string nodeId(id);
    const bool hasPublicId = !nodeId.empty();
    if (!hasPublicId) {
      nodeId = "\x1fwyrm-text-" + std::to_string(nextGeneratedId++);
    }
    auto child = std::make_unique<Node>(kind, std::move(nodeId));
    child->hasPublicId = hasPublicId;
    Node& result = *child;
    parent.children.push_back(std::move(child));
    return result;
  }

  void setCurrent() const noexcept { Clay_SetCurrentContext(clayContext); }

  void openElement(Node& node, const Clay_ElementDeclaration& declaration) {
    Clay__OpenElement();
    Clay__ConfigureOpenElement(declaration);
    node.clayId = declaration.id;
  }

  Clay_ElementDeclaration declaration(Node& node, Clay_LayoutConfig layout) {
    Clay_ElementDeclaration result{};
    result.id = Clay_GetElementId(clayString(node.id));
    result.layout = layout;
    node.clayId = result.id;
    return result;
  }

  Clay_Vector2 scrollOffset(Clay_ElementId id) const noexcept {
    const Clay_ScrollContainerData data = Clay_GetScrollContainerData(id);
    return data.found && data.scrollPosition != nullptr ? *data.scrollPosition : Clay_Vector2{0.0f, 0.0f};
  }

  void buildNode(Node& node, bool useWrapped) {
    if (node.kind == Kind::Text) {
      Clay_ElementDeclaration wrapper = declaration(node, clayLayout(node.textStyle.size, {}, 0.0f, Direction::Column,
                                                                     node.textStyle.align, Align::Start));
      openElement(node, wrapper);
      Clay_TextElementConfig config{};
      config.textColor = clayColor(node.textStyle.color);
      config.fontSize = pixels(std::max(node.textStyle.fontSize, 1.0f));
      config.textAlignment = node.textStyle.align == Align::Center
                                 ? CLAY_TEXT_ALIGN_CENTER
                                 : node.textStyle.align == Align::End ? CLAY_TEXT_ALIGN_RIGHT : CLAY_TEXT_ALIGN_LEFT;
      config.wrapMode = node.textStyle.wrap ? (useWrapped && !node.wrappedText.empty() ? CLAY_TEXT_WRAP_NEWLINES
                                                                                     : CLAY_TEXT_WRAP_WORDS)
                                            : CLAY_TEXT_WRAP_NONE;
      const std::string& contents = useWrapped && !node.wrappedText.empty() ? node.wrappedText : node.text;
      Clay__OpenTextElement(clayString(contents), Clay__StoreTextElementConfig(config));
      Clay__CloseElement();
      return;
    }

    Clay_LayoutConfig layout{};
    switch (node.kind) {
      case Kind::Root:
      case Kind::Panel:
        layout = clayLayout(node.panelStyle.size, node.panelStyle.padding, node.panelStyle.gap,
                            node.panelStyle.direction, node.panelStyle.alignX, node.panelStyle.alignY);
        break;
      case Kind::Button:
        layout = clayLayout(node.buttonStyle.size, node.buttonStyle.padding, 0.0f, Direction::Column,
                            Align::Center, Align::Center);
        break;
      case Kind::Image: {
        Size imageSize = node.imageStyle.size;
        if (imageSize.width.sizing == Sizing::Fit && imageSize.height.sizing == Sizing::Fit) {
          const auto extent = node.texture->extent();
          imageSize.width = Axis::fixed(static_cast<float>(extent.width));
          imageSize.height = Axis::fixed(static_cast<float>(extent.height));
        }
        layout = clayLayout(imageSize, {}, 0.0f, Direction::Column, Align::Start, Align::Start);
        break;
      }
      case Kind::Text:
        return;
    }

    Clay_ElementDeclaration element = declaration(node, layout);
    switch (node.kind) {
      case Kind::Root:
      case Kind::Panel:
        element.backgroundColor = clayColor(node.panelStyle.background);
        element.border = {clayColor(node.panelStyle.borderColor),
                          {pixels(node.panelStyle.borderWidth.left), pixels(node.panelStyle.borderWidth.right),
                           pixels(node.panelStyle.borderWidth.top), pixels(node.panelStyle.borderWidth.bottom), 0}};
        element.clip = {node.panelStyle.clipX || node.panelStyle.scrollX,
                        node.panelStyle.clipY || node.panelStyle.scrollY, scrollOffset(element.id)};
        break;
      case Kind::Button: {
        const bool isHovered = Clay_PointerOver(element.id);
        const bool isPressed = isHovered && inputDown;
        const auto& style = node.buttonStyle;
        element.backgroundColor = clayColor(isPressed ? style.pressedBackground
                                                      : isHovered ? style.hoverBackground : style.background);
        element.border = {clayColor(style.borderColor),
                          {pixels(style.borderWidth.left), pixels(style.borderWidth.right),
                           pixels(style.borderWidth.top), pixels(style.borderWidth.bottom), 0}};
        break;
      }
      case Kind::Image:
        element.image.imageData = node.texture;
        element.backgroundColor = clayColor(node.imageStyle.tint);
        break;
      case Kind::Text:
        break;
    }
    openElement(node, element);
    for (auto& child : node.children) {
      buildNode(*child, useWrapped);
    }
    Clay__CloseElement();
  }

  void buildRoot(bool useWrapped) {
    Clay_BeginLayout();
    Clay_ElementDeclaration rootDeclaration =
        declaration(root, clayLayout(root.panelStyle.size, root.panelStyle.padding, root.panelStyle.gap,
                                     root.panelStyle.direction, root.panelStyle.alignX, root.panelStyle.alignY));
    rootDeclaration.backgroundColor = clayColor(root.panelStyle.background);
    rootDeclaration.border = {clayColor(root.panelStyle.borderColor),
                              {pixels(root.panelStyle.borderWidth.left), pixels(root.panelStyle.borderWidth.right),
                               pixels(root.panelStyle.borderWidth.top), pixels(root.panelStyle.borderWidth.bottom), 0}};
    rootDeclaration.clip = {root.panelStyle.clipX || root.panelStyle.scrollX,
                            root.panelStyle.clipY || root.panelStyle.scrollY, scrollOffset(rootDeclaration.id)};
    openElement(root, rootDeclaration);
    for (auto& child : root.children) {
      buildNode(*child, useWrapped);
    }
    Clay__CloseElement();
    commands = Clay_EndLayout();
  }

  void gatherNodes(Node& node, std::vector<Node*>& nodes) {
    if (node.kind == Kind::Text && node.textStyle.wrap && hasCjk(node.text)) {
      nodes.push_back(&node);
    }
    for (auto& child : node.children) {
      gatherNodes(*child, nodes);
    }
  }

  void gatherResults(Node& node) {
    if (node.kind != Kind::Text && node.kind != Kind::Root && node.hasPublicId) {
      const Clay_ElementData data = Clay_GetElementData(node.clayId);
      Result result{};
      result.id = node.id;
      result.clayId = node.clayId.id;
      result.bounds.found = data.found;
      if (data.found) {
        result.bounds.rect = {data.boundingBox.x, data.boundingBox.y, data.boundingBox.width, data.boundingBox.height};
      }
      result.interaction.hovered = Clay_PointerOver(node.clayId);
      results.push_back(std::move(result));
    }
    for (auto& child : node.children) {
      gatherResults(*child);
    }
  }

  void drawBorder(render2d::SpriteBatch& batch, const Clay_RenderCommand& command) const {
    const auto& border = command.renderData.border;
    const render2d::Color color = renderColor(border.color);
    const auto& box = command.boundingBox;
    const float left = std::min(static_cast<float>(border.width.left), box.width);
    const float right = std::min(static_cast<float>(border.width.right), box.width);
    const float top = std::min(static_cast<float>(border.width.top), box.height);
    const float bottom = std::min(static_cast<float>(border.width.bottom), box.height);
    if (top > 0.0f) {
      batch.drawRect({box.x, box.y, box.width, top}, color);
    }
    if (bottom > 0.0f) {
      batch.drawRect({box.x, box.y + box.height - bottom, box.width, bottom}, color);
    }
    const float middleHeight = std::max(box.height - top - bottom, 0.0f);
    if (left > 0.0f) {
      batch.drawRect({box.x, box.y + top, left, middleHeight}, color);
    }
    if (right > 0.0f) {
      batch.drawRect({box.x + box.width - right, box.y + top, right, middleHeight}, color);
    }
  }

  void drawCommands(render2d::SpriteBatch& batch) {
    int clipDepth = 0;
    for (int32_t index = 0; index < commands.length; ++index) {
      Clay_RenderCommand* command = Clay_RenderCommandArray_Get(&commands, index);
      const Clay_BoundingBox& box = command->boundingBox;
      const render2d::Rect rect{box.x, box.y, box.width, box.height};
      switch (command->commandType) {
        case CLAY_RENDER_COMMAND_TYPE_RECTANGLE:
          batch.drawRect(rect, renderColor(command->renderData.rectangle.backgroundColor));
          break;
        case CLAY_RENDER_COMMAND_TYPE_BORDER:
          drawBorder(batch, *command);
          break;
        case CLAY_RENDER_COMMAND_TYPE_TEXT: {
          const auto& textData = command->renderData.text;
          const float scale = static_cast<float>(textData.fontSize) / std::max(font.lineHeight(), 1.0f);
          batch.drawText(font,
                         std::string_view(textData.stringContents.chars,
                                          static_cast<std::size_t>(textData.stringContents.length)),
                         {box.x, box.y}, scale, renderColor(textData.textColor));
          break;
        }
        case CLAY_RENDER_COMMAND_TYPE_IMAGE: {
          auto* texture = static_cast<render2d::Texture*>(command->renderData.image.imageData);
          if (texture != nullptr) {
            const auto extent = texture->extent();
            batch.draw(*texture, rect, {0.0f, 0.0f, static_cast<float>(extent.width),
                                        static_cast<float>(extent.height)},
                       renderColor(command->renderData.image.backgroundColor));
          }
          break;
        }
        case CLAY_RENDER_COMMAND_TYPE_SCISSOR_START:
          batch.pushClipRect(rect);
          ++clipDepth;
          break;
        case CLAY_RENDER_COMMAND_TYPE_SCISSOR_END:
          if (clipDepth > 0) {
            batch.popClipRect();
            --clipDepth;
          }
          break;
        default:
          break;
      }
    }
    while (clipDepth > 0) {
      batch.popClipRect();
      --clipDepth;
    }
  }

  render2d::Font& font;
  std::unique_ptr<std::byte[]> clayMemory;
  Clay_Context* clayContext = nullptr;
  Node root{Kind::Root, "\x1fwyrm-root"};
  std::vector<Node*> panelStack;
  std::vector<Result> results;
  Clay_RenderCommandArray commands{};
  glm::vec2 pointer{};
  glm::vec2 scroll{};
  float deltaTime = 1.0f / 60.0f;
  bool inputDown = false;
  bool inputPressed = false;
  bool inputReleased = false;
  bool hasLayout = false;
  std::uint32_t capturedId = 0;
  std::uint32_t nextGeneratedId = 0;
  std::string layoutError;

};

Context::Context(render2d::Font& font) : impl_(std::make_unique<Impl>(font)) {}

Context::~Context() = default;

void Context::begin(const core::InputState& input, glm::vec2 viewport, float deltaTime, PanelStyle rootStyle) {
  if (impl_->hasLayout) {
    impl_->hasLayout = false;
  }
  impl_->setCurrent();
  impl_->root.children.clear();
  impl_->panelStack.clear();
  impl_->results.clear();
  impl_->commands = {};
  impl_->nextGeneratedId = 0;
  impl_->layoutError.clear();
  impl_->pointer = input.mousePosition();
  impl_->scroll = input.scrollDelta();
  impl_->deltaTime = std::max(deltaTime, 0.0f);
  impl_->inputDown = input.mouseDown(core::MouseButton::Left);
  impl_->inputPressed = input.mousePressed(core::MouseButton::Left);
  impl_->inputReleased = input.mouseReleased(core::MouseButton::Left);
  impl_->root.panelStyle = rootStyle;
  impl_->root.panelStyle.size = {Axis::grow(), Axis::grow()};
  impl_->panelStack.push_back(&impl_->root);
  Clay_SetLayoutDimensions({std::max(viewport.x, 0.0f), std::max(viewport.y, 0.0f)});
  Clay_SetPointerState({impl_->pointer.x, impl_->pointer.y}, impl_->inputDown);
  Clay_UpdateScrollContainers(false, {impl_->scroll.x, impl_->scroll.y}, impl_->deltaTime);
}

void Context::panel(std::string_view id, PanelStyle style) {
  if (impl_->panelStack.empty()) {
    throw std::logic_error("ui::Context::begin must precede panel");
  }
  Impl::Node& node = impl_->append(*impl_->panelStack.back(), Impl::Kind::Panel, id);
  node.panelStyle = style;
  impl_->panelStack.push_back(&node);
}

void Context::endPanel() {
  if (impl_->panelStack.size() <= 1) {
    throw std::logic_error("ui::Context::endPanel has no matching panel");
  }
  impl_->panelStack.pop_back();
}

void Context::text(std::string_view utf8, TextStyle style) {
  if (impl_->panelStack.empty()) {
    throw std::logic_error("ui::Context::begin must precede text");
  }
  Impl::Node& node = impl_->append(*impl_->panelStack.back(), Impl::Kind::Text, {});
  node.text.assign(utf8);
  node.textStyle = style;
}

void Context::button(std::string_view id, std::string_view label, ButtonStyle style) {
  if (impl_->panelStack.empty()) {
    throw std::logic_error("ui::Context::begin must precede button");
  }
  Impl::Node& node = impl_->append(*impl_->panelStack.back(), Impl::Kind::Button, id);
  node.buttonStyle = style;
  Impl::Node& labelNode = impl_->append(node, Impl::Kind::Text, {});
  labelNode.text.assign(label);
  labelNode.textStyle.size = {Axis::grow(), Axis::fit()};
  labelNode.textStyle.color = style.textColor;
  labelNode.textStyle.fontSize = style.fontSize;
  labelNode.textStyle.align = Align::Center;
}

void Context::image(std::string_view id, render2d::Texture& texture, ImageStyle style) {
  if (impl_->panelStack.empty()) {
    throw std::logic_error("ui::Context::begin must precede image");
  }
  Impl::Node& node = impl_->append(*impl_->panelStack.back(), Impl::Kind::Image, id);
  node.texture = &texture;
  node.imageStyle = style;
}

void Context::finish() {
  if (impl_->panelStack.empty()) {
    throw std::logic_error("ui::Context::begin must precede finish");
  }
  if (impl_->panelStack.size() != 1) {
    throw std::logic_error("ui::Context::finish called with an unclosed panel");
  }
  impl_->setCurrent();
  impl_->buildRoot(false);
  if (!impl_->layoutError.empty()) {
    throw std::runtime_error("Clay layout failed: " + impl_->layoutError);
  }

  std::vector<Impl::Node*> wrapNodes;
  impl_->gatherNodes(impl_->root, wrapNodes);
  bool hasWrappedText = false;
  for (Impl::Node* node : wrapNodes) {
    const Clay_ElementData box = Clay_GetElementData(node->clayId);
    if (!box.found) {
      continue;
    }
    const float fontSize = static_cast<float>(pixels(std::max(node->textStyle.fontSize, 1.0f)));
    const float scale = fontSize / std::max(impl_->font.lineHeight(), 1.0f);
    node->wrappedText = wrapAtGlyphs(node->text, box.boundingBox.width, scale, impl_->font);
    hasWrappedText = hasWrappedText || node->wrappedText != node->text;
  }
  if (hasWrappedText) {
    impl_->buildRoot(true);
    if (!impl_->layoutError.empty()) {
      throw std::runtime_error("Clay layout failed: " + impl_->layoutError);
    }
  }

  Clay_SetPointerState({impl_->pointer.x, impl_->pointer.y}, impl_->inputDown);
  impl_->results.clear();
  impl_->gatherResults(impl_->root);
  std::uint32_t hoveredId = 0;
  for (const auto& result : impl_->results) {
    if (result.interaction.hovered) {
      hoveredId = result.clayId;
    }
  }
  if (impl_->inputPressed && hoveredId != 0) {
    impl_->capturedId = hoveredId;
  }
  for (auto& result : impl_->results) {
    const std::uint32_t id = result.clayId;
    result.interaction.pressed = id == impl_->capturedId && impl_->inputDown;
    if (id == impl_->capturedId && result.interaction.hovered &&
        (impl_->inputReleased || (impl_->inputPressed && impl_->inputReleased))) {
      result.interaction.clicked = true;
    }
  }
  if (impl_->inputReleased) {
    impl_->capturedId = 0;
  }
  impl_->hasLayout = true;
  impl_->panelStack.clear();
}

Interaction Context::interaction(std::string_view id) const noexcept {
  for (const auto& result : impl_->results) {
    if (result.id == id) {
      return result.interaction;
    }
  }
  return {};
}

bool Context::hovered(std::string_view id) const noexcept {
  return interaction(id).hovered;
}

bool Context::clicked(std::string_view id) const noexcept {
  return interaction(id).clicked;
}

ElementBounds Context::bounds(std::string_view id) const noexcept {
  for (const auto& result : impl_->results) {
    if (result.id == id) {
      return result.bounds;
    }
  }
  return {};
}

void Context::render(render2d::SpriteBatch& batch) const {
  if (!impl_->hasLayout) {
    throw std::logic_error("ui::Context::finish must precede render");
  }
  impl_->drawCommands(batch);
}

}  // namespace wyrm::ui
