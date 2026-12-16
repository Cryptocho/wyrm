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

void eraseLastUtf8Codepoint(std::string& text) noexcept {
  if (text.empty()) {
    return;
  }
  std::size_t lastStart = 0;
  for (std::size_t offset = 0; offset < text.size();) {
    lastStart = offset;
    std::size_t next = offset;
    decodeUtf8(text, offset, next);
    offset = next > offset ? next : offset + 1;
  }
  text.erase(lastStart);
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
  const auto appendGlyphRun = [&](std::string_view run) {
    if (run.empty()) {
      return;
    }
    if ((line.empty() && widthOf(run) <= maxWidth) ||
        (!line.empty() && widthOf(line) + widthOf(run) <= maxWidth)) {
      line.append(run);
      return;
    }

    if (line.empty() || widthOf(run) > maxWidth) {
      for (std::size_t offset = 0; offset < run.size();) {
        std::size_t next = offset;
        const std::uint32_t codepoint = decodeUtf8(run, offset, next);
        const std::string_view glyph = run.substr(offset, next - offset);
        if (!line.empty() && widthOf(line) + widthOf(glyph) > maxWidth &&
            !isClosingPunctuation(codepoint)) {
          const std::size_t openingStart = trailingOpeningPunctuation();
          if (openingStart != std::string::npos && openingStart > 0) {
            std::string opening = line.substr(openingStart);
            line.erase(openingStart);
            appendLine();
            result.push_back('\n');
            line = std::move(opening);
          } else if (openingStart == std::string::npos) {
            appendLine();
            result.push_back('\n');
          }
        }
        line.append(glyph);
        offset = next;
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
    std::size_t preeditCaret = 0;
    std::size_t displayStart = 0;
    std::size_t displayEnd = 0;
    std::size_t displayCaret = 0;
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
      node->displayStart = 0;
      node->displayEnd = node->text.size();
      node->displayCaret = node->text.size();
      if (focused) {
        const std::string fullText = node->text + node->preeditText;
        const std::size_t caret = utf8BoundaryAtOrBefore(fullText, node->text.size() + node->preeditCaret);
        std::size_t start = 0;
        std::size_t end = fullText.size();
        const Clay_ElementData fieldData = Clay_GetElementData(node->clayId);
        if (node->textFieldStyle.size.width.sizing != Sizing::Fit && fieldData.found) {
          const float availableWidth = std::max(
              fieldData.boundingBox.width - node->textFieldStyle.padding.left - node->textFieldStyle.padding.right,
              0.0f);
          const float fontSize = static_cast<float>(pixels(std::max(node->textFieldStyle.fontSize, 1.0f)));
          const float scale = fontSize / std::max(font.lineHeight(), 1.0f);
          std::vector<std::size_t> boundaries{0};
          for (std::size_t offset = 0; offset < fullText.size();) {
            std::size_t next = offset;
            decodeUtf8(fullText, offset, next);
            offset = next > offset ? next : offset + 1;
            boundaries.push_back(offset);
          }
          const auto caretBoundary = std::lower_bound(boundaries.begin(), boundaries.end(), caret);
          const std::size_t caretIndex = static_cast<std::size_t>(caretBoundary - boundaries.begin());
          const auto prefixFits = [&](std::size_t index) {
            std::string candidate(fullText.substr(boundaries[index], caret - boundaries[index]));
            candidate.push_back('|');
            return font.measureText(candidate, scale).x <= availableWidth;
          };
          std::size_t startIndex = 0;
          if (!prefixFits(startIndex)) {
            std::size_t low = 0;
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
          const std::string prefix(fullText.substr(start, caret - start));
          const auto suffixFits = [&](std::size_t index) {
            std::string candidate = prefix + "|";
            candidate.append(fullText.substr(caret, boundaries[index] - caret));
            return font.measureText(candidate, scale).x <= availableWidth;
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
        }
        node->displayStart = start;
        node->displayEnd = end;
        node->displayCaret = caret;
        visible = fullText.substr(start, caret - start);
        visible.push_back('|');
        visible.append(fullText.substr(caret, end - caret));
      } else {
        node->preeditText.clear();
        node->preeditCaret = 0;
      }
      if (node->children.front()->text != visible) {
        node->children.front()->text = std::move(visible);
        changed = true;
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
            if (command->userData != nullptr) {
              const auto* node = static_cast<const Node*>(command->userData);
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
          }
          batch.drawText(font,
                         std::string_view(textData.stringContents.chars,
                                          static_cast<std::size_t>(textData.stringContents.length)),
                         {box.x, box.y}, scale, renderColor(textData.textColor));
          if (clipOwner != nullptr && !clipOwner->preeditText.empty()) {
            const std::string fullText = clipOwner->text + clipOwner->preeditText;
            const std::size_t compositionStart = std::max(clipOwner->displayStart, clipOwner->text.size());
            const std::size_t compositionEnd =
                std::min(clipOwner->displayEnd, clipOwner->text.size() + clipOwner->preeditText.size());
            if (compositionStart < compositionEnd) {
              const auto prefix = std::string_view(fullText).substr(clipOwner->displayStart,
                                                                    compositionStart - clipOwner->displayStart);
              std::string composition(fullText.substr(compositionStart, compositionEnd - compositionStart));
              if (clipOwner->displayCaret >= compositionStart && clipOwner->displayCaret <= compositionEnd) {
                const std::size_t caretInComposition = clipOwner->displayCaret - compositionStart;
                composition.insert(caretInComposition, "|");
              }
              const float underlineX = box.x + font.measureText(prefix, scale).x;
              const float underlineWidth = font.measureText(composition, scale).x;
              if (underlineWidth > 0.0f) {
                batch.drawRect({underlineX, box.y + std::max(box.height - 1.0f, 0.0f), underlineWidth, 1.0f},
                               renderColor(textData.textColor));
              }
            }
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
  bool inputBackspace = false;
  bool inputEnter = false;
  bool inputEscape = false;
  bool inputPaste = false;
  bool preeditActive = false;
  bool suppressCompositionKeys = false;
  bool keyboardCaptureThisStep = false;
  bool pointerCaptureThisStep = false;
  bool focusedFieldDeclared = false;
  std::string inputText;
  std::string preeditText;
  std::size_t preeditCaret = 0;
  std::optional<core::Rect2D> textInputArea;
  std::string focusedFieldId;
  std::string originalFieldValue;
  std::function<std::string()> clipboardReader;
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
  impl_->preeditText = input.preeditText();
  impl_->preeditCaret = input.preeditCaret();
  impl_->preeditActive = !impl_->preeditText.empty();
  impl_->suppressCompositionKeys =
      impl_->preeditActive || (input.preeditChanged() && previousPreeditActive);
  impl_->inputDown = input.mouseDown(core::MouseButton::Left);
  impl_->inputPressed = input.mousePressed(core::MouseButton::Left);
  impl_->inputReleased = input.mouseReleased(core::MouseButton::Left);
  impl_->inputBackspace = input.keyPressed(core::Key::Backspace);
  impl_->inputEnter = input.keyPressed(core::Key::Enter);
  impl_->inputEscape = input.keyPressed(core::Key::Escape);
  impl_->inputPaste = input.keyPressed(core::Key::V, core::Modifier::Control);
  impl_->inputText = input.textInput();
  impl_->keyboardCaptureThisStep = false;
  impl_->pointerCaptureThisStep = false;
  impl_->focusedFieldDeclared = false;
  impl_->textInputArea.reset();
  if (impl_->inputCancelled) {
    impl_->capturedId = 0;
    impl_->capturedPointerControl = false;
    impl_->focusedFieldId.clear();
    impl_->originalFieldValue.clear();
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

  if (node.hasPublicId && impl_->focusedFieldId == node.id) {
    impl_->focusedFieldDeclared = true;
    impl_->keyboardCaptureThisStep = true;
    node.preeditText = impl_->preeditText;
    node.preeditCaret = utf8BoundaryAtOrBefore(node.preeditText, impl_->preeditCaret);
    if (impl_->inputEscape && !impl_->suppressCompositionKeys) {
      node.text = impl_->originalFieldValue;
      impl_->focusedFieldId.clear();
      impl_->originalFieldValue.clear();
    } else {
      if (impl_->inputBackspace && !impl_->suppressCompositionKeys) {
        eraseLastUtf8Codepoint(node.text);
      }
      appendSingleLine(node.text, impl_->inputText);
      if (impl_->inputPaste && impl_->clipboardReader) {
        appendSingleLine(node.text, impl_->clipboardReader());
      }
      if (impl_->inputEnter && !impl_->suppressCompositionKeys) {
        node.submitted = true;
        impl_->focusedFieldId.clear();
        impl_->originalFieldValue.clear();
      }
    }
  }
  value = node.text;

  Impl::Node& labelNode = impl_->append(node, Impl::Kind::Text, {});
  labelNode.text = node.text;
  if (node.hasPublicId && impl_->focusedFieldId == node.id) {
    const std::size_t caret = node.text.size() + node.preeditCaret;
    labelNode.text += node.preeditText;
    labelNode.text.insert(caret, "|");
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
  if (impl_->inputPressed) {
    if (hoveredNode != nullptr && hoveredNode->kind == Impl::Kind::TextField) {
      if (impl_->focusedFieldId != hoveredNode->id) {
        impl_->focusedFieldId = hoveredNode->id;
        impl_->originalFieldValue = hoveredNode->text;
      }
      hoveredNode->preeditText = impl_->preeditText;
      hoveredNode->preeditCaret = utf8BoundaryAtOrBefore(hoveredNode->preeditText, impl_->preeditCaret);
      impl_->focusedFieldDeclared = true;
      impl_->keyboardCaptureThisStep = true;
    } else {
      impl_->focusedFieldId.clear();
      impl_->originalFieldValue.clear();
    }
  }
  if (!impl_->focusedFieldId.empty() && !impl_->focusedFieldDeclared) {
    impl_->focusedFieldId.clear();
    impl_->originalFieldValue.clear();
  }
  if (impl_->focusedFieldId.empty()) {
    impl_->preeditText.clear();
    impl_->preeditCaret = 0;
    impl_->preeditActive = false;
  }
  if (impl_->updateTextFieldDisplays()) {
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
      if (!textData.found) {
        break;
      }
      const std::string fullText = node->text + node->preeditText;
      const std::string_view caretPrefix =
          std::string_view(fullText).substr(node->displayStart, node->displayCaret - node->displayStart);
      const float fontSize = static_cast<float>(pixels(std::max(node->textFieldStyle.fontSize, 1.0f)));
      const float scale = fontSize / std::max(impl_->font.lineHeight(), 1.0f);
      impl_->textInputArea = core::Rect2D{textData.boundingBox.x + impl_->font.measureText(caretPrefix, scale).x,
                                         textData.boundingBox.y, 1.0f, textData.boundingBox.height};
      break;
    }
  }
  impl_->hasLayout = true;
  impl_->panelStack.clear();
}

void Context::setClipboardReader(std::function<std::string()> reader) {
  impl_->clipboardReader = std::move(reader);
}

bool Context::capturesPointer() const noexcept {
  return impl_->pointerCaptureThisStep;
}

bool Context::capturesKeyboard() const noexcept {
  return impl_->keyboardCaptureThisStep;
}

std::optional<core::Rect2D> Context::textInputArea() const noexcept {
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
