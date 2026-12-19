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

std::size_t utf8BoundaryAtOrBefore(std::string_view text, std::size_t byteOffset) noexcept {
  const std::size_t target = std::min(byteOffset, text.size());
  for (std::size_t offset = 0; offset < text.size();) {
    std::size_t next = offset;
    decodeUtf8(text, offset, next);
    if (next >= target) {
      return next == target ? target : offset;
    }
    offset = next > offset ? next : offset + 1;
  }
  return text.size();
}

std::size_t previousUtf8Boundary(std::string_view text, std::size_t byteOffset) noexcept {
  const std::size_t target = utf8BoundaryAtOrBefore(text, byteOffset);
  if (target == 0) {
    return 0;
  }
  std::size_t previous = 0;
  for (std::size_t offset = 0; offset < target;) {
    previous = offset;
    std::size_t next = offset;
    decodeUtf8(text, offset, next);
    offset = next > offset ? next : offset + 1;
  }
  return previous;
}

std::size_t nextUtf8Boundary(std::string_view text, std::size_t byteOffset) noexcept {
  const std::size_t start = utf8BoundaryAtOrBefore(text, byteOffset);
  if (start >= text.size()) {
    return text.size();
  }
  std::size_t next = start;
  decodeUtf8(text, start, next);
  return next > start ? next : start + 1;
}

bool isCjk(std::uint32_t codepoint) noexcept {
  return (codepoint >= 0x2e80 && codepoint <= 0x2fff) || (codepoint >= 0x3000 && codepoint <= 0x30ff) ||
         (codepoint >= 0x31f0 && codepoint <= 0x31ff) || (codepoint >= 0x3400 && codepoint <= 0x9fff) ||
         (codepoint >= 0xf900 && codepoint <= 0xfaff) || (codepoint >= 0xff01 && codepoint <= 0xff60) ||
         (codepoint >= 0x20000 && codepoint <= 0x3134f);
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

void appendSingleLine(std::string& destination, std::string_view text) {
  for (std::size_t offset = 0; offset < text.size();) {
    std::size_t next = offset;
    const std::uint32_t codepoint = decodeUtf8(text, offset, next);
    if (next == offset) {
      ++offset;
      continue;
    }
    if (codepoint >= 0x20 && codepoint != 0x7f && codepoint != 0x85 && codepoint != 0x2028 &&
        codepoint != 0x2029) {
      const std::size_t count = next - offset;
      destination.append(text.substr(offset, count));
    }
    offset = next;
  }
}

bool isClosingPunctuation(std::uint32_t codepoint) noexcept {
  constexpr std::u32string_view punctuation = U"、。〉》」』】〕〗〙〛，．！？）］｝｡｣”’";
  return punctuation.find(static_cast<char32_t>(codepoint)) != std::u32string_view::npos;
}

bool isOpeningPunctuation(std::uint32_t codepoint) noexcept {
  constexpr std::u32string_view punctuation = U"〈《「『【〔〖〘〚（［｛｢“‘";
  return punctuation.find(static_cast<char32_t>(codepoint)) != std::u32string_view::npos;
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
  const auto trailingOpeningPunctuation = [&]() {
    std::size_t lastStart = std::string::npos;
    std::uint32_t lastCodepoint = 0;
    for (std::size_t offset = 0; offset < line.size();) {
      std::size_t next = offset;
      lastCodepoint = decodeUtf8(line, offset, next);
      lastStart = offset;
      offset = next;
    }
    return isOpeningPunctuation(lastCodepoint) ? lastStart : std::string::npos;
  };
  const auto appendGlyph = [&](std::string_view glyph, std::uint32_t codepoint) {
    if (!line.empty()) {
      const float lineWidth = widthOf(line);
      const float glyphWidth = widthOf(glyph);
      const bool lineAlreadyOverWidth = lineWidth > maxWidth;
      const bool closingMarkFitsException = isClosingPunctuation(codepoint) && !lineAlreadyOverWidth;
      if (lineWidth + glyphWidth > maxWidth && !closingMarkFitsException) {
        const std::size_t openingStart = trailingOpeningPunctuation();
        if (!lineAlreadyOverWidth && openingStart != std::string::npos && openingStart > 0) {
          std::string opening = line.substr(openingStart);
          line.erase(openingStart);
          appendLine();
          result.push_back('\n');
          line = std::move(opening);
        } else if (openingStart == std::string::npos || lineAlreadyOverWidth) {
          appendLine();
          result.push_back('\n');
        }
      }
    }
    line.append(glyph);
  };
  const auto appendGlyphRun = [&](std::string_view run) {
    if (run.empty()) {
      return;
    }
    const float runWidth = widthOf(run);
    if ((line.empty() && runWidth <= maxWidth) ||
        (!line.empty() && widthOf(line) + runWidth <= maxWidth)) {
      line.append(run);
      return;
    }

    if (line.empty() || runWidth > maxWidth) {
      for (std::size_t offset = 0; offset < run.size();) {
        std::size_t next = offset;
        const std::uint32_t codepoint = decodeUtf8(run, offset, next);
        std::size_t unitEnd = next;
        while (unitEnd < run.size()) {
          std::size_t unitNext = unitEnd;
          if (!isClosingPunctuation(decodeUtf8(run, unitEnd, unitNext))) {
            break;
          }
          unitEnd = unitNext;
        }

        const std::string_view unit = run.substr(offset, unitEnd - offset);
        const float unitWidth = widthOf(unit);
        if (!isClosingPunctuation(codepoint) && unitWidth <= maxWidth) {
          appendGlyph(unit, codepoint);
        } else {
          for (std::size_t glyphOffset = offset; glyphOffset < unitEnd;) {
            std::size_t glyphEnd = glyphOffset;
            const auto fallbackCodepoint = decodeUtf8(run, glyphOffset, glyphEnd);
            appendGlyph(run.substr(glyphOffset, glyphEnd - glyphOffset), fallbackCodepoint);
            glyphOffset = glyphEnd;
          }
        }
        offset = unitEnd;
      }
      return;
    }

    if (!line.empty()) {
      appendLine();
      result.push_back('\n');
    }
    line.append(run);
  };

  std::size_t paragraphStart = 0;
  while (paragraphStart <= text.size()) {
    const std::size_t newline = text.find_first_of("\r\n", paragraphStart);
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
      appendGlyphRun(text.substr(cursor, end - cursor));
      cursor = end;
    }
    appendLine();
    if (newline != std::string_view::npos) {
      result.push_back('\n');
      paragraphStart = newline + (text[newline] == '\r' && newline + 1 < text.size() && text[newline + 1] == '\n'
                                      ? 2
                                      : 1);
    } else {
      break;
    }
  }
  return result;
}

}  // namespace

struct Context::Impl final {
  enum class Kind { Root, Panel, Text, Button, TextField, Image };

  struct Node final {
    explicit Node(Kind nodeKind, std::string nodeId) : kind(nodeKind), id(std::move(nodeId)) {}

    Kind kind;
    std::string id;
    std::string text;
    std::string wrappedText;
    std::string preeditText;
    std::string displayText;
    std::size_t preeditCaret = 0;
    std::size_t displayStart = 0;
    std::size_t displayEnd = 0;
    std::size_t displayCaret = 0;
    std::size_t displayCompositionStart = 0;
    std::size_t displaySelectionStart = 0;
    std::size_t displaySelectionEnd = 0;
    PanelStyle panelStyle{};
    TextStyle textStyle{};
    ButtonStyle buttonStyle{};
    TextFieldStyle textFieldStyle{};
    ImageStyle imageStyle{};
    render2d::Texture* texture = nullptr;
    Node* clipOwner = nullptr;
    render2d::Rect clipRect{};
    std::vector<std::unique_ptr<Node>> children;
    Clay_ElementId clayId{};
    bool hasPublicId = false;
    bool submitted = false;
    Interaction interaction{};
  };

  struct Result final {
    std::string id;
    std::uint32_t clayId = 0;
    ElementBounds bounds{};
    Node* node = nullptr;
  };

  struct EditInput final {
    bool backspace = false;
    bool deleteForward = false;
    bool left = false;
    bool right = false;
    bool home = false;
    bool end = false;
    bool enter = false;
    bool escape = false;
    bool selectAll = false;
    bool copy = false;
    bool cut = false;
    bool paste = false;
    bool shiftLeft = false;
    bool shiftRight = false;
    bool shiftHome = false;
    bool shiftEnd = false;
  };

  struct EditState final {
    std::string originalValue;
    std::string lastValue;
    std::size_t caret = 0;
    std::size_t anchor = 0;
    std::size_t displayStart = 0;
    std::size_t displayEnd = 0;
  };

  explicit Impl(render2d::Font& loadedFont) : font(loadedFont) {
    Clay_Context* const previousContext = Clay_GetCurrentContext();
    try {
      const std::size_t capacity = static_cast<std::size_t>(Clay_MinMemorySize());
      clayMemory = std::make_unique<std::byte[]>(capacity);
      Clay_Arena arena = Clay_CreateArenaWithCapacityAndMemory(capacity, clayMemory.get());
      clayContext = Clay_Initialize(arena, {1.0f, 1.0f}, makeErrorHandler(this));
      if (clayContext == nullptr) {
        throw std::runtime_error("Clay context initialization failed");
      }
      Clay_SetMeasureTextFunction(measureText, this);
    } catch (...) {
      Clay_SetCurrentContext(previousContext);
      throw;
    }
    Clay_SetCurrentContext(previousContext);
  }

  ~Impl() {
    if (Clay_GetCurrentContext() == clayContext) {
      Clay_SetCurrentContext(nullptr);
    }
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

  Clay_Vector2 scrollOffset(Clay_ElementId id, const PanelStyle& style) const noexcept {
    const Clay_ScrollContainerData data = Clay_GetScrollContainerData(id);
    if (!data.found || data.scrollPosition == nullptr) {
      return {};
    }
    if (!style.scrollX) {
      data.scrollPosition->x = 0.0f;
    }
    if (!style.scrollY) {
      data.scrollPosition->y = 0.0f;
    }
    return *data.scrollPosition;
  }

  void buildNode(Node& node, bool useWrapped) {
    if (node.kind == Kind::Text) {
      Clay_ElementDeclaration wrapper = declaration(node, clayLayout(node.textStyle.size, {}, 0.0f, Direction::Column,
                                                                     node.textStyle.align, Align::Start));
      openElement(node, wrapper);
      Clay_TextElementConfig config{};
      config.textColor = clayColor(node.textStyle.color);
      config.fontSize = pixels(std::max(node.textStyle.fontSize, 1.0f));
      config.userData = node.clipOwner;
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
      case Kind::TextField:
        layout = clayLayout(node.textFieldStyle.size, node.textFieldStyle.padding, 0.0f, Direction::Column,
                            Align::Start, Align::Center);
        break;
      case Kind::Image: {
        Size imageSize = node.imageStyle.size;
        const auto extent = node.texture->extent();
        if (imageSize.width.sizing == Sizing::Fit) {
          imageSize.width = Axis::fixed(static_cast<float>(extent.width));
        }
        if (imageSize.height.sizing == Sizing::Fit) {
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
                        node.panelStyle.clipY || node.panelStyle.scrollY, scrollOffset(element.id, node.panelStyle)};
        break;
      case Kind::Button: {
        const auto& style = node.buttonStyle;
        element.backgroundColor = clayColor(style.background);
        if (element.backgroundColor.a <= 0.0f) {
          element.backgroundColor.a = 1.0f;
        }
        element.userData = &node;
        element.border = {clayColor(style.borderColor),
                          {pixels(style.borderWidth.left), pixels(style.borderWidth.right),
                           pixels(style.borderWidth.top), pixels(style.borderWidth.bottom), 0}};
        break;
      }
      case Kind::TextField: {
        const auto& style = node.textFieldStyle;
        element.backgroundColor = clayColor(style.background);
        if (element.backgroundColor.a <= 0.0f) {
          element.backgroundColor.a = 1.0f;
        }
        element.userData = &node;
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
                            root.panelStyle.clipY || root.panelStyle.scrollY,
                            scrollOffset(rootDeclaration.id, root.panelStyle)};
    openElement(root, rootDeclaration);
    for (auto& child : root.children) {
      buildNode(*child, useWrapped);
    }
    Clay__CloseElement();
    commands = Clay_EndLayout();
  }

  void gatherNodes(Node& node, std::vector<std::pair<Node*, float>>& nodes, float ancestorWidth) {
    float childWidth = ancestorWidth;
    if (node.kind == Kind::Root || node.kind == Kind::Panel || node.kind == Kind::Button ||
        node.kind == Kind::TextField) {
      const Clay_ElementData data = Clay_GetElementData(node.clayId);
      if (data.found) {
        const Insets padding = node.kind == Kind::Button      ? node.buttonStyle.padding
                               : node.kind == Kind::TextField ? node.textFieldStyle.padding
                                                             : node.panelStyle.padding;
        childWidth = std::min(childWidth, std::max(data.boundingBox.width - padding.left - padding.right, 0.0f));
      }
    }
    if (node.kind == Kind::Text && node.textStyle.wrap && hasCjk(node.text)) {
      nodes.emplace_back(&node, childWidth);
    }
    for (auto& child : node.children) {
      gatherNodes(*child, nodes, childWidth);
    }
  }

  void gatherResults(Node& node) {
    const Clay_ElementData data =
        node.kind == Kind::TextField || (node.kind != Kind::Text && node.kind != Kind::Root && node.hasPublicId)
            ? Clay_GetElementData(node.clayId)
            : Clay_ElementData{};
    if (node.kind == Kind::TextField && data.found) {
      node.clipRect = {data.boundingBox.x, data.boundingBox.y, data.boundingBox.width, data.boundingBox.height};
    }
    if (node.kind != Kind::Text && node.kind != Kind::Root && node.hasPublicId) {
      Result result{};
      result.id = node.id;
      result.clayId = node.clayId.id;
      result.node = &node;
      result.bounds.found = data.found;
      if (data.found) {
        result.bounds.rect = {data.boundingBox.x, data.boundingBox.y, data.boundingBox.width, data.boundingBox.height};
      }
      node.interaction.hovered = Clay_PointerOver(node.clayId);
      results.push_back(std::move(result));
    }
    for (auto& child : node.children) {
      gatherResults(*child);
    }
  }

  bool updateTextFieldDisplays() {
    bool changed = false;
    for (const auto& result : results) {
      Node* const node = result.node;
      if (node == nullptr || node->kind != Kind::TextField || node->children.empty()) {
        continue;
      }
      const bool focused = node->id == focusedFieldId;
      std::string visible = node->text;
      const std::size_t priorDisplayStart = node->displayStart;
      node->displayStart = 0;
      node->displayEnd = node->text.size();
      node->displayCaret = node->text.size();
      node->displaySelectionStart = node->text.size();
      node->displaySelectionEnd = node->text.size();
      node->displayCompositionStart = 0;
      if (focused) {
        const std::size_t selectionStart = std::min(edit.caret, edit.anchor);
        const std::size_t selectionEnd = std::max(edit.caret, edit.anchor);
        const std::size_t insertion = node->preeditText.empty() ? edit.caret : selectionStart;
        const std::size_t replacedEnd = node->preeditText.empty() ? insertion : selectionEnd;
        node->displayCompositionStart = insertion;
        node->displayText.assign(node->text.data(), insertion);
        node->displayText += node->preeditText;
        node->displayText.append(node->text.data() + replacedEnd, node->text.size() - replacedEnd);
        const std::size_t caret = insertion + node->preeditCaret;
        node->displaySelectionStart = node->preeditText.empty() ? selectionStart : insertion;
        node->displaySelectionEnd = node->preeditText.empty() ? selectionEnd : insertion;
        std::size_t start = utf8BoundaryAtOrBefore(node->displayText, std::min(priorDisplayStart, insertion));
        std::size_t end = node->displayText.size();
        const Clay_ElementData fieldData = Clay_GetElementData(node->clayId);
        if (node->textFieldStyle.size.width.sizing != Sizing::Fit && fieldData.found) {
          const float availableWidth = std::max(
              fieldData.boundingBox.width - node->textFieldStyle.padding.left - node->textFieldStyle.padding.right,
              0.0f);
          const float fontSize = static_cast<float>(pixels(std::max(node->textFieldStyle.fontSize, 1.0f)));
          const float scale = fontSize / std::max(font.lineHeight(), 1.0f);
          std::vector<std::size_t> boundaries{0};
          for (std::size_t offset = 0; offset < node->displayText.size();) {
            std::size_t next = offset;
            decodeUtf8(node->displayText, offset, next);
            offset = next > offset ? next : offset + 1;
            boundaries.push_back(offset);
          }
          const auto caretBoundary = std::lower_bound(boundaries.begin(), boundaries.end(), caret);
          const std::size_t caretIndex = static_cast<std::size_t>(caretBoundary - boundaries.begin());
          const auto prefixFits = [&](std::size_t index) {
            const std::string_view candidate(node->displayText.data() + boundaries[index], caret - boundaries[index]);
            return font.measureText(candidate, scale).x + 1.0f <= availableWidth;
          };
          std::size_t startIndex = static_cast<std::size_t>(
              std::lower_bound(boundaries.begin(), boundaries.end(), start) - boundaries.begin());
          if (!prefixFits(startIndex)) {
            std::size_t low = startIndex;
            std::size_t high = caretIndex;
            while (low < high) {
              const std::size_t middle = low + (high - low) / 2;
              if (prefixFits(middle)) {
                high = middle;
              } else {
                low = middle + 1;
              }
            }
            startIndex = low;
          }
          start = boundaries[startIndex];
          const auto suffixFits = [&](std::size_t index) {
            const std::string_view candidate(node->displayText.data() + start, boundaries[index] - start);
            return font.measureText(candidate, scale).x + 1.0f <= availableWidth;
          };
          std::size_t low = caretIndex;
          std::size_t high = boundaries.size() - 1;
          while (low < high) {
            const std::size_t middle = low + (high - low + 1) / 2;
            if (suffixFits(middle)) {
              low = middle;
            } else {
              high = middle - 1;
            }
          }
          end = boundaries[low];
          if (caret == node->displayText.size() && startIndex > 0 &&
              font.measureText(std::string_view(node->displayText).substr(start, end - start), scale).x + 1.0f <
                  availableWidth) {
            low = 0;
            std::size_t high = startIndex;
            while (low < high) {
              const std::size_t middle = low + (high - low) / 2;
              const std::string_view candidate(node->displayText.data() + boundaries[middle], end - boundaries[middle]);
              if (font.measureText(candidate, scale).x + 1.0f <= availableWidth) {
                high = middle;
              } else {
                low = middle + 1;
              }
            }
            startIndex = low;
            start = boundaries[startIndex];
          }
        }
        node->displayStart = start;
        node->displayEnd = end;
        node->displayCaret = caret;
        visible = node->displayText.substr(start, end - start);
      } else {
        node->preeditText.clear();
        node->preeditCaret = 0;
        node->displayText = node->text;
      }
      if (node->children.front()->text != visible) {
        node->children.front()->text = std::move(visible);
        changed = true;
      }
      if (focused) {
        edit.displayStart = node->displayStart;
        edit.displayEnd = node->displayEnd;
      }
    }
    return changed;
  }

  void drawBorder(render2d::SpriteBatch& batch, const Clay_RenderCommand& command) const {
    const auto& border = command.renderData.border;
    const render2d::Color color = renderColor(border.color);
    const auto& box = command.boundingBox;
    if (box.width <= 0.0f || box.height <= 0.0f) {
      return;
    }
    const float left = std::min(static_cast<float>(border.width.left), box.width);
    const float right = std::min(static_cast<float>(border.width.right), box.width);
    const float top = std::min(static_cast<float>(border.width.top), box.height);
    const float bottom = std::min(static_cast<float>(border.width.bottom), box.height);
    const auto drawRectIfPositive = [&batch, color](render2d::Rect rect) {
      if (rect.width > 0.0f && rect.height > 0.0f) {
        batch.drawRect(rect, color);
      }
    };
    if (top > 0.0f) {
      drawRectIfPositive({box.x, box.y, box.width, top});
    }
    if (bottom > 0.0f) {
      drawRectIfPositive({box.x, box.y + box.height - bottom, box.width, bottom});
    }
    const float middleHeight = std::max(box.height - top - bottom, 0.0f);
    if (left > 0.0f) {
      drawRectIfPositive({box.x, box.y + top, left, middleHeight});
    }
    if (right > 0.0f) {
      drawRectIfPositive({box.x + box.width - right, box.y + top, right, middleHeight});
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
          if (rect.width > 0.0f && rect.height > 0.0f) {
            Clay_Color color = command->renderData.rectangle.backgroundColor;
            const auto* node = static_cast<const Node*>(command->userData);
            if (command->userData != nullptr) {
              if (node->kind == Kind::Button) {
                const auto& style = node->buttonStyle;
                color = clayColor(node->interaction.pressed ? style.pressedBackground
                                                            : node->interaction.hovered ? style.hoverBackground
                                                                                       : style.background);
              } else if (node->kind == Kind::TextField) {
                const auto& style = node->textFieldStyle;
                color = clayColor(node->interaction.focused ? style.focusedBackground
                                                            : node->interaction.hovered ? style.hoverBackground
                                                                                       : style.background);
              }
            }
            batch.drawRect(rect, renderColor(color));
            if (node != nullptr && node->kind == Kind::TextField && node->id == focusedFieldId &&
                !node->children.empty() && node->children.front()->text.empty() && textInputArea.has_value()) {
              batch.pushClipRect(node->clipRect);
              batch.drawRect({textInputArea->x, textInputArea->y + 1.0f, 1.0f,
                              std::max(textInputArea->height - 2.0f, 1.0f)},
                             node->textFieldStyle.textColor);
              batch.popClipRect();
            }
          }
          break;
        case CLAY_RENDER_COMMAND_TYPE_BORDER:
          drawBorder(batch, *command);
          break;
        case CLAY_RENDER_COMMAND_TYPE_TEXT: {
          const auto& textData = command->renderData.text;
          const float scale = static_cast<float>(textData.fontSize) / std::max(font.lineHeight(), 1.0f);
          const auto* clipOwner = static_cast<const Node*>(command->userData);
          if (clipOwner != nullptr) {
            batch.pushClipRect(clipOwner->clipRect);
            const std::size_t selectionStart = std::max(clipOwner->displayStart,
                                                        clipOwner->displaySelectionStart);
            const std::size_t selectionEnd = std::min(clipOwner->displayEnd,
                                                      clipOwner->displaySelectionEnd);
            if (selectionStart < selectionEnd) {
              const std::string_view before(clipOwner->displayText.data() + clipOwner->displayStart,
                                            selectionStart - clipOwner->displayStart);
              const std::string_view selected(clipOwner->displayText.data() + selectionStart,
                                              selectionEnd - selectionStart);
              const float selectionX = box.x + font.measureText(before, scale).x;
              const float selectionWidth = font.measureText(selected, scale).x;
              if (selectionWidth > 0.0f && box.height > 0.0f) {
                batch.drawRect({selectionX, box.y, selectionWidth, box.height},
                               {0.24f, 0.43f, 0.72f, 0.72f});
              }
            }
          }
          batch.drawText(font,
                         std::string_view(textData.stringContents.chars,
                                          static_cast<std::size_t>(textData.stringContents.length)),
                         {box.x, box.y}, scale, renderColor(textData.textColor));
          if (clipOwner != nullptr && !clipOwner->preeditText.empty()) {
            const std::size_t compositionStart =
                std::max(clipOwner->displayStart, clipOwner->displayCompositionStart);
            const std::size_t compositionEnd =
                std::min(clipOwner->displayEnd,
                         clipOwner->displayCompositionStart + clipOwner->preeditText.size());
            if (compositionStart < compositionEnd) {
              const auto prefix = std::string_view(clipOwner->displayText)
                                      .substr(clipOwner->displayStart,
                                              compositionStart - clipOwner->displayStart);
              const auto composition = std::string_view(clipOwner->displayText).substr(
                  compositionStart, compositionEnd - compositionStart);
              const float underlineX = box.x + font.measureText(prefix, scale).x;
              const float underlineWidth = font.measureText(composition, scale).x;
              if (underlineWidth > 0.0f) {
                batch.drawRect({underlineX, box.y + std::max(box.height - 1.0f, 0.0f), underlineWidth, 1.0f},
                               renderColor(textData.textColor));
              }
            }
          }
          if (clipOwner != nullptr && clipOwner->id == focusedFieldId && box.height > 0.0f) {
            const std::string_view caretPrefix(clipOwner->displayText.data() + clipOwner->displayStart,
                                               clipOwner->displayCaret - clipOwner->displayStart);
            const float caretX = box.x + font.measureText(caretPrefix, scale).x;
            batch.drawRect({caretX, box.y + 1.0f, 1.0f, std::max(box.height - 2.0f, 1.0f)},
                           renderColor(textData.textColor));
          }
          if (clipOwner != nullptr) {
            batch.popClipRect();
          }
          break;
        }
        case CLAY_RENDER_COMMAND_TYPE_IMAGE: {
          auto* texture = static_cast<render2d::Texture*>(command->renderData.image.imageData);
          if (texture != nullptr && rect.width > 0.0f && rect.height > 0.0f) {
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
  bool inputCancelled = false;
  bool shiftDown = false;
  EditInput editInput{};
  bool preeditActive = false;
  bool suppressCompositionKeys = false;
  bool keyboardCaptureThisStep = false;
  bool pointerCaptureThisStep = false;
  bool focusedFieldDeclared = false;
  std::string inputText;
  std::string preeditText;
  std::size_t preeditCaret = 0;
  std::optional<core::TextInputArea> textInputArea;
  std::string focusedFieldId;
  EditState edit{};
  std::function<std::string()> clipboardReader;
  std::function<void(std::string_view)> clipboardWriter;
  bool hasLayout = false;
  std::uint32_t capturedId = 0;
  bool capturedPointerControl = false;
  std::uint32_t nextGeneratedId = 0;
  std::string layoutError;

};

Context::Context(render2d::Font& font) : impl_(std::make_unique<Impl>(font)) {}

Context::~Context() = default;

void Context::begin(const core::InputState& input, glm::vec2 viewport, float deltaTime, PanelStyle rootStyle) {
  impl_->setCurrent();
  const bool previousPreeditActive = impl_->preeditActive;
  impl_->pointer = input.mousePosition();
  impl_->scroll = input.scrollDelta();
  impl_->deltaTime = std::max(deltaTime, 0.0f);
  impl_->inputCancelled = input.cancelled();
  if (input.preeditChanged() || input.preeditText().empty()) {
    impl_->preeditText = input.preeditText();
    impl_->preeditCaret = input.preeditCaret();
  }
  impl_->preeditActive = !impl_->preeditText.empty();
  impl_->suppressCompositionKeys =
      impl_->preeditActive || (input.preeditChanged() && previousPreeditActive);
  impl_->inputDown = input.mouseDown(core::MouseButton::Left);
  impl_->inputPressed = input.mousePressed(core::MouseButton::Left);
  impl_->inputReleased = input.mouseReleased(core::MouseButton::Left);
  auto& editInput = impl_->editInput;
  editInput = {};
  editInput.backspace = input.keyPressed(core::Key::Backspace);
  editInput.deleteForward = input.keyPressed(core::Key::Delete);
  editInput.left = input.keyPressed(core::Key::Left);
  editInput.right = input.keyPressed(core::Key::Right);
  editInput.home = input.keyPressed(core::Key::Home);
  editInput.end = input.keyPressed(core::Key::End);
  editInput.enter = input.keyPressed(core::Key::Enter) || input.keyPressed(core::Key::KeypadEnter);
  editInput.escape = input.keyPressed(core::Key::Escape);
  editInput.selectAll = input.keyPressed(core::Key::A, core::Modifier::Control);
  editInput.copy = input.keyPressed(core::Key::C, core::Modifier::Control);
  editInput.cut = input.keyPressed(core::Key::X, core::Modifier::Control);
  editInput.paste = input.keyPressed(core::Key::V, core::Modifier::Control);
  editInput.shiftLeft = input.keyPressed(core::Key::Left, core::Modifier::Shift);
  editInput.shiftRight = input.keyPressed(core::Key::Right, core::Modifier::Shift);
  editInput.shiftHome = input.keyPressed(core::Key::Home, core::Modifier::Shift);
  editInput.shiftEnd = input.keyPressed(core::Key::End, core::Modifier::Shift);
  impl_->shiftDown = input.keyDown(core::Key::LeftShift) || input.keyDown(core::Key::RightShift);
  impl_->inputText = input.textInput();
  impl_->keyboardCaptureThisStep = false;
  impl_->pointerCaptureThisStep = false;
  impl_->focusedFieldDeclared = false;
  impl_->textInputArea.reset();
  if (impl_->inputCancelled) {
    impl_->capturedId = 0;
    impl_->capturedPointerControl = false;
    impl_->focusedFieldId.clear();
    impl_->edit = {};
    impl_->preeditText.clear();
    impl_->preeditCaret = 0;
    impl_->preeditActive = false;
    impl_->suppressCompositionKeys = false;
  }
  Clay_SetLayoutDimensions({std::max(viewport.x, 0.0f), std::max(viewport.y, 0.0f)});
  Clay_SetPointerState({impl_->pointer.x, impl_->pointer.y}, impl_->inputDown);
  Clay_UpdateScrollContainers(false, {impl_->scroll.x, impl_->scroll.y}, impl_->deltaTime);
  impl_->hasLayout = false;
  impl_->results.clear();
  impl_->root.children.clear();
  impl_->panelStack.clear();
  impl_->commands = {};
  impl_->nextGeneratedId = 0;
  impl_->layoutError.clear();
  impl_->root.panelStyle = rootStyle;
  impl_->root.panelStyle.size = {Axis::grow(), Axis::grow()};
  impl_->panelStack.push_back(&impl_->root);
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

void Context::textField(std::string_view id, std::string& value, TextFieldStyle style) {
  if (impl_->panelStack.empty()) {
    throw std::logic_error("ui::Context::begin must precede textField");
  }
  Impl::Node& node = impl_->append(*impl_->panelStack.back(), Impl::Kind::TextField, id);
  node.textFieldStyle = style;
  node.text = value;
  node.displayStart = 0;
  node.displayEnd = node.text.size();

  if (node.hasPublicId && impl_->focusedFieldId == node.id) {
    impl_->focusedFieldDeclared = true;
    impl_->keyboardCaptureThisStep = true;
    auto& edit = impl_->edit;
    if (edit.lastValue != value) {
      edit.caret = value.size();
      edit.anchor = edit.caret;
      edit.displayStart = 0;
      edit.displayEnd = value.size();
    }
    edit.caret = utf8BoundaryAtOrBefore(node.text, edit.caret);
    edit.anchor = utf8BoundaryAtOrBefore(node.text, edit.anchor);
    node.preeditText = impl_->preeditText;
    node.preeditCaret = utf8BoundaryAtOrBefore(node.preeditText, impl_->preeditCaret);
    node.displayStart = std::min(edit.displayStart, node.text.size());
    node.displayEnd = std::min(std::max(edit.displayEnd, node.displayStart), node.text.size());
    const auto& keys = impl_->editInput;
    if (keys.escape && !impl_->suppressCompositionKeys) {
      node.text = edit.originalValue;
      edit.caret = node.text.size();
      edit.anchor = edit.caret;
      edit.lastValue.clear();
      impl_->focusedFieldId.clear();
      edit.originalValue.clear();
    } else {
      const auto selectionRange = [&]() {
        return std::pair{std::min(edit.caret, edit.anchor), std::max(edit.caret, edit.anchor)};
      };
      auto eraseSelection = [&]() {
        const auto [start, end] = selectionRange();
        if (start == end) {
          return false;
        }
        node.text.erase(start, end - start);
        edit.caret = start;
        edit.anchor = start;
        return true;
      };
      auto insertText = [&](std::string_view text) {
        std::string filtered;
        appendSingleLine(filtered, text);
        if (filtered.empty()) {
          return;
        }
        eraseSelection();
        node.text.insert(edit.caret, filtered);
        edit.caret += filtered.size();
        edit.anchor = edit.caret;
      };

      if (!impl_->suppressCompositionKeys) {
        if (keys.selectAll) {
          edit.anchor = 0;
          edit.caret = node.text.size();
        }
        if (keys.copy || keys.cut) {
          const auto [start, end] = selectionRange();
          if (start < end && impl_->clipboardWriter) {
            impl_->clipboardWriter(std::string_view(node.text).substr(start, end - start));
            if (keys.cut) {
              eraseSelection();
            }
          }
        }
        if (keys.left) {
          const bool shift = keys.shiftLeft;
          const bool hasSelection = edit.caret != edit.anchor;
          if (!shift && hasSelection) {
            edit.caret = std::min(edit.caret, edit.anchor);
          } else {
            edit.caret = previousUtf8Boundary(node.text, edit.caret);
          }
          if (!shift) {
            edit.anchor = edit.caret;
          }
        } else if (keys.right) {
          const bool shift = keys.shiftRight;
          const bool hasSelection = edit.caret != edit.anchor;
          if (!shift && hasSelection) {
            edit.caret = std::max(edit.caret, edit.anchor);
          } else {
            edit.caret = nextUtf8Boundary(node.text, edit.caret);
          }
          if (!shift) {
            edit.anchor = edit.caret;
          }
        }
        if (keys.home || keys.end) {
          const bool shift = keys.home ? keys.shiftHome : keys.shiftEnd;
          edit.caret = keys.home ? 0 : node.text.size();
          if (!shift) {
            edit.anchor = edit.caret;
          }
        }
        if (keys.backspace) {
          if (!eraseSelection() && edit.caret > 0) {
            const std::size_t previous = previousUtf8Boundary(node.text, edit.caret);
            node.text.erase(previous, edit.caret - previous);
            edit.caret = previous;
            edit.anchor = previous;
          }
        } else if (keys.deleteForward) {
          if (!eraseSelection() && edit.caret < node.text.size()) {
            const std::size_t next = nextUtf8Boundary(node.text, edit.caret);
            node.text.erase(edit.caret, next - edit.caret);
            edit.anchor = edit.caret;
          }
        }
      }
      insertText(impl_->inputText);
      if (!impl_->suppressCompositionKeys && keys.paste && impl_->clipboardReader) {
        insertText(impl_->clipboardReader());
      }
      if (keys.enter && !impl_->suppressCompositionKeys) {
        node.submitted = true;
        impl_->focusedFieldId.clear();
        edit.lastValue.clear();
        edit.originalValue.clear();
      }
    }
  }
  value = node.text;

  Impl::Node& labelNode = impl_->append(node, Impl::Kind::Text, {});
  labelNode.text = node.text;
  if (node.hasPublicId && impl_->focusedFieldId == node.id) {
    impl_->edit.lastValue = node.text;
    impl_->edit.displayStart = node.displayStart;
    impl_->edit.displayEnd = node.displayEnd;
  }
  labelNode.clipOwner = &node;
  labelNode.textStyle.size = {Axis::grow(), Axis::fit()};
  labelNode.textStyle.color = style.textColor;
  labelNode.textStyle.fontSize = style.fontSize;
  labelNode.textStyle.wrap = false;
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

  std::vector<std::pair<Impl::Node*, float>> wrapNodes;
  impl_->gatherNodes(impl_->root, wrapNodes, std::numeric_limits<float>::max());
  bool hasWrappedText = false;
  for (const auto& [node, ancestorWidth] : wrapNodes) {
    const Clay_ElementData box = Clay_GetElementData(node->clayId);
    if (!box.found) {
      continue;
    }
    const float fontSize = static_cast<float>(pixels(std::max(node->textStyle.fontSize, 1.0f)));
    const float scale = fontSize / std::max(impl_->font.lineHeight(), 1.0f);
    node->wrappedText = wrapAtGlyphs(node->text, std::min(box.boundingBox.width, ancestorWidth), scale, impl_->font);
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
  Impl::Node* hoveredNode = nullptr;
  for (const auto& result : impl_->results) {
    if (result.node->interaction.hovered) {
      hoveredId = result.clayId;
      hoveredNode = result.node;
    }
  }
  const std::uint32_t previousCapturedId = impl_->capturedId;
  const bool previousCapturedControl = impl_->capturedPointerControl;
  std::uint32_t clickedId = 0;
  const bool capturedThroughStep =
      previousCapturedControl && (impl_->inputDown || impl_->inputReleased);
  if (impl_->inputReleased) {
    if (previousCapturedId != 0) {
      for (const auto& result : impl_->results) {
        if (result.clayId == previousCapturedId && result.node->interaction.hovered) {
          clickedId = previousCapturedId;
          break;
        }
      }
    } else if (impl_->inputPressed && !impl_->inputDown) {
      clickedId = hoveredId;
    }
    impl_->capturedId = 0;
    impl_->capturedPointerControl = false;
  }
  if (impl_->inputPressed && impl_->inputDown) {
    impl_->capturedId = hoveredId;
    impl_->capturedPointerControl = false;
    impl_->capturedPointerControl =
        hoveredNode != nullptr &&
        (hoveredNode->kind == Impl::Kind::Button || hoveredNode->kind == Impl::Kind::TextField);
  }
  bool clickedFieldWasAlreadyFocused = false;
  if (impl_->inputPressed) {
    if (hoveredNode != nullptr && hoveredNode->kind == Impl::Kind::TextField) {
      clickedFieldWasAlreadyFocused = impl_->focusedFieldId == hoveredNode->id;
      if (impl_->focusedFieldId != hoveredNode->id) {
        impl_->preeditText.clear();
        impl_->preeditCaret = 0;
        impl_->preeditActive = false;
        impl_->suppressCompositionKeys = false;
        impl_->focusedFieldId = hoveredNode->id;
        impl_->edit.originalValue = hoveredNode->text;
        impl_->edit.lastValue = hoveredNode->text;
        impl_->edit.caret = hoveredNode->text.size();
        impl_->edit.anchor = impl_->edit.caret;
        impl_->edit.displayStart = 0;
        impl_->edit.displayEnd = hoveredNode->text.size();
      }
      hoveredNode->preeditText = impl_->preeditText;
      hoveredNode->preeditCaret = utf8BoundaryAtOrBefore(hoveredNode->preeditText, impl_->preeditCaret);
      impl_->focusedFieldDeclared = true;
      impl_->keyboardCaptureThisStep = true;
    } else {
      impl_->focusedFieldId.clear();
      impl_->edit.originalValue.clear();
      impl_->edit.lastValue.clear();
    }
  }
  if (!impl_->focusedFieldId.empty() && !impl_->focusedFieldDeclared) {
    impl_->focusedFieldId.clear();
    impl_->edit.originalValue.clear();
    impl_->edit.lastValue.clear();
  }
  if (impl_->focusedFieldId.empty()) {
    impl_->preeditText.clear();
    impl_->preeditCaret = 0;
    impl_->preeditActive = false;
  }
  if (impl_->inputPressed && !impl_->preeditActive && hoveredNode != nullptr &&
      hoveredNode->kind == Impl::Kind::TextField &&
      impl_->focusedFieldId == hoveredNode->id && !hoveredNode->children.empty()) {
    const Clay_ElementData textData = Clay_GetElementData(hoveredNode->children.front()->clayId);
    if (textData.found) {
      const float scale = static_cast<float>(pixels(std::max(hoveredNode->textFieldStyle.fontSize, 1.0f))) /
                          std::max(impl_->font.lineHeight(), 1.0f);
      std::size_t start = clickedFieldWasAlreadyFocused
                              ? std::min(hoveredNode->displayStart, hoveredNode->text.size())
                              : 0;
      std::size_t end = clickedFieldWasAlreadyFocused
                            ? std::clamp(hoveredNode->displayEnd, start, hoveredNode->text.size())
                            : hoveredNode->text.size();
      float availableWidth = std::numeric_limits<float>::max();
      if (!clickedFieldWasAlreadyFocused &&
          hoveredNode->textFieldStyle.size.width.sizing != Sizing::Fit) {
        const Clay_ElementData fieldData = Clay_GetElementData(hoveredNode->clayId);
        availableWidth = fieldData.found
                             ? std::max(fieldData.boundingBox.width - hoveredNode->textFieldStyle.padding.left -
                                            hoveredNode->textFieldStyle.padding.right,
                                        0.0f)
                             : 0.0f;
      }
      const float targetX = impl_->pointer.x - textData.boundingBox.x;
      std::size_t nearest = start;
      float nearestDistance = std::abs(targetX);
      for (std::size_t offset = start; offset < end;) {
        std::size_t next = offset;
        decodeUtf8(hoveredNode->text, offset, next);
        offset = next > offset ? next : offset + 1;
        const float x = impl_->font.measureText(
                            std::string_view(hoveredNode->text).substr(start, offset - start), scale)
                            .x;
        if (!clickedFieldWasAlreadyFocused && x > availableWidth) {
          break;
        }
        const float distance = std::abs(targetX - x);
        if (distance < nearestDistance) {
          nearest = offset;
          nearestDistance = distance;
        }
      }
      impl_->edit.caret = nearest;
      if (!impl_->shiftDown) {
        impl_->edit.anchor = nearest;
      }
    }
  }
  const bool displayChanged = impl_->updateTextFieldDisplays();
  if (displayChanged) {
    impl_->buildRoot(hasWrappedText);
    if (!impl_->layoutError.empty()) {
      throw std::runtime_error("Clay layout failed: " + impl_->layoutError);
    }
    Clay_SetPointerState({impl_->pointer.x, impl_->pointer.y}, impl_->inputDown);
    impl_->results.clear();
    impl_->gatherResults(impl_->root);
  }
  for (auto& result : impl_->results) {
    const std::uint32_t id = result.clayId;
    result.node->interaction.pressed = id == impl_->capturedId && impl_->inputDown;
    result.node->interaction.clicked = id == clickedId;
    result.node->interaction.focused =
        result.node->kind == Impl::Kind::TextField && result.node->id == impl_->focusedFieldId;
    result.node->interaction.submitted = result.node->submitted;
  }
  const bool clickedControl =
      std::any_of(impl_->results.begin(), impl_->results.end(), [clickedId](const auto& result) {
        return result.clayId == clickedId &&
               (result.node->kind == Impl::Kind::Button || result.node->kind == Impl::Kind::TextField);
      });
  impl_->pointerCaptureThisStep =
      capturedThroughStep || (impl_->capturedPointerControl && impl_->inputDown) || clickedControl;
  impl_->textInputArea.reset();
  if (!impl_->focusedFieldId.empty()) {
    for (const auto& result : impl_->results) {
      const Impl::Node* const node = result.node;
      if (node == nullptr || node->kind != Impl::Kind::TextField || node->id != impl_->focusedFieldId ||
          node->children.empty()) {
        continue;
      }
      const Clay_ElementData textData = Clay_GetElementData(node->children.front()->clayId);
      const std::string_view caretPrefix =
          std::string_view(node->displayText).substr(node->displayStart, node->displayCaret - node->displayStart);
      const float fontSize = static_cast<float>(pixels(std::max(node->textFieldStyle.fontSize, 1.0f)));
      const float scale = fontSize / std::max(impl_->font.lineHeight(), 1.0f);
      if (textData.found && textData.boundingBox.height > 0.0f) {
        impl_->textInputArea =
            core::TextInputArea{
                {textData.boundingBox.x + impl_->font.measureText(caretPrefix, scale).x,
                 textData.boundingBox.y, 1.0f, textData.boundingBox.height},
                static_cast<std::uint64_t>(node->clayId.id) + 1};
      } else {
        const Clay_ElementData fieldData = Clay_GetElementData(node->clayId);
        if (fieldData.found) {
          const auto topInset = pixels(node->textFieldStyle.padding.top);
          const auto bottomInset = pixels(node->textFieldStyle.padding.bottom);
          const float innerHeight = std::max(fieldData.boundingBox.height - topInset - bottomInset, 0.0f);
          const float caretHeight = std::min(impl_->font.lineHeight() * scale, innerHeight);
          const float y = fieldData.boundingBox.y + topInset + std::max((innerHeight - caretHeight) * 0.5f, 0.0f);
          const auto leftInset = pixels(node->textFieldStyle.padding.left);
          const float x = fieldData.boundingBox.x + leftInset + impl_->font.measureText(caretPrefix, scale).x;
          impl_->textInputArea =
              core::TextInputArea{{x, y, 1.0f, caretHeight}, static_cast<std::uint64_t>(node->clayId.id) + 1};
        }
      }
      break;
    }
  }
  impl_->hasLayout = true;
  impl_->panelStack.clear();
}

void Context::setClipboardReader(std::function<std::string()> reader) {
  impl_->clipboardReader = std::move(reader);
}

void Context::setClipboardWriter(std::function<void(std::string_view)> writer) {
  impl_->clipboardWriter = std::move(writer);
}

bool Context::capturesPointer() const noexcept {
  return impl_->pointerCaptureThisStep;
}

bool Context::capturesKeyboard() const noexcept {
  return impl_->keyboardCaptureThisStep;
}

std::optional<core::TextInputArea> Context::textInputArea() const noexcept {
  return impl_->textInputArea;
}

Interaction Context::interaction(std::string_view id) const noexcept {
  for (const auto& result : impl_->results) {
    if (result.id == id) {
      return result.node != nullptr ? result.node->interaction : Interaction{};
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
