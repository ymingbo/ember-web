/*
 * ------------------------------------------------------------------------
 * 名称：mcp-input-tools.cpp
 * 说明：MCP 输入类模拟器工具：emu_input（按键、一段文字、手柄、Family BASIC 键盘的接入与
 *       全部松开），返回里都带输入后的运行模式 mode。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * 备注：按键与手柄按下、松开之间运行若干帧让机器读到；文字按美式键盘布局转成物理键位（键位取
 *       KeyboardEvent.code，由各机型的键盘模块换成各自的键码或扫描码），需要 Shift 的符号先按下
 *       ShiftLeft；多数机型的键盘不按 Shift 出小写、
 *       按 Shift 出大写，金字塔、中华学习机与苹果 II 系列
 *       的键盘上电默认大写，字母的 Shift 要反过来。手柄按键掩码的位序是 A、B、选择、开始、上、下、
 *       左、右（第 0 位到第 7 位）。手柄的 sequence 把一连串“按住这些键运行这么多帧”放在一次调用里，
 *       用来做需要持续按住和组合按键的动作（如跑动中起跳）。
 * ------------------------------------------------------------------------
 */

#include <algorithm>
#include <array>
#include <cctype>
#include <optional>
#include <utility>

#include "infra/debug/mcp/mcp-emulator-tools.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::infra::debug {

using nlohmann::json;

namespace {

/** 按键默认按下、松开后运行的帧数；输入文字时松开也是 8 帧，更短会丢键。 */
constexpr std::int64_t KEY_DOWN_FRAMES = 8;
constexpr std::int64_t KEY_UP_FRAMES = 4;
constexpr std::int64_t TEXT_UP_FRAMES = 8;

/** 手柄分段按键最多的段数与每段最多的帧数。 */
constexpr std::size_t MAX_PAD_STEPS = 64;
constexpr std::int64_t MAX_PAD_STEP_FRAMES = 600;

/** 用来按住的 Shift 键位。 */
constexpr const char* SHIFT_CODE = "ShiftLeft";

/** 键盘上电默认大写、按 Shift 才出小写的机型；苹果 II 系列没有小写字形，字母总是大写，同样处理。 */
constexpr std::array<std::string_view, 9> UPPERCASE_DEFAULT_MACHINES{"pec9588", "pec586", "cec1", "cece", "cec2000", "apple2", "apple2plus", "apple2e", "apple2ee"};

/** 一次按键：键位，以及按下时是否要同时按住 Shift。 */
struct KeyStroke {
  std::string code;
  bool shift;
};

/** 不用 Shift 的符号字符对应的键位。 */
constexpr std::array<std::pair<char, const char*>, 14> PLAIN_SYMBOLS{{{' ', "Space"}, {'\n', "Enter"}, {'\t', "Tab"}, {'-', "Minus"}, {'=', "Equal"}, {'[', "BracketLeft"}, {']', "BracketRight"}, {'\\', "Backslash"}, {';', "Semicolon"}, {'\'', "Quote"}, {',', "Comma"}, {'.', "Period"}, {'/', "Slash"}, {'`', "Backquote"}}};

/** 要 Shift 的符号字符对应的键位。 */
constexpr std::array<std::pair<char, const char*>, 21> SHIFTED_SYMBOLS{{{'!', "Digit1"}, {'@', "Digit2"}, {'#', "Digit3"}, {'$', "Digit4"}, {'%', "Digit5"}, {'^', "Digit6"}, {'&', "Digit7"}, {'*', "Digit8"}, {'(', "Digit9"}, {')', "Digit0"}, {'_', "Minus"}, {'+', "Equal"}, {'{', "BracketLeft"}, {'}', "BracketRight"}, {'|', "Backslash"}, {':', "Semicolon"}, {'"', "Quote"}, {'<', "Comma"}, {'>', "Period"}, {'?', "Slash"}, {'~', "Backquote"}}};

/** 手柄按键名对应的掩码位。 */
constexpr std::array<std::pair<std::string_view, int>, 8> PAD_BITS{{{"a", 1}, {"b", 2}, {"select", 4}, {"start", 8}, {"up", 16}, {"down", 32}, {"left", 64}, {"right", 128}}};

bool isUppercaseDefault(const std::string& machine) { return std::ranges::find(UPPERCASE_DEFAULT_MACHINES, std::string_view(machine)) != UPPERCASE_DEFAULT_MACHINES.end(); }

/** 机器现在的运行模式（paused、running）；输入工具的返回都带上它，调用方才知道机器是不是暂停着。 */
json modeOf(const ToolRequests& request) {
  const auto status = request("runtime.status");
  return status.value("mode", std::string());
}

/** 一个 ASCII 字符对应的按键；没有对应的键位时为空。 */
std::optional<KeyStroke> keyStrokeOf(char c, bool uppercaseDefault) {
  if (c >= 'a' && c <= 'z') return KeyStroke{std::string("Key") + static_cast<char>(c - 'a' + 'A'), uppercaseDefault};
  if (c >= 'A' && c <= 'Z') return KeyStroke{std::string("Key") + c, !uppercaseDefault};
  if (c >= '0' && c <= '9') return KeyStroke{std::string("Digit") + c, false};
  for (const auto& [symbol, code] : PLAIN_SYMBOLS) {
    if (symbol == c) return KeyStroke{code, false};
  }
  for (const auto& [symbol, code] : SHIFTED_SYMBOLS) {
    if (symbol == c) return KeyStroke{code, true};
  }
  return std::nullopt;
}

/** 文字里从 index 起的那个字符（可能是多字节）的 UTF-8 文字，用于错误说明。 */
std::string characterAt(const std::string& text, std::size_t index) {
  std::size_t end = index + 1;
  while (end < text.size() && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) ++end;
  return text.substr(index, end - index);
}

/** 把文字转成按键序列；回车符 \r 忽略，换行是 Enter；有无法输入的字符时抛出参数错误。 */
std::vector<KeyStroke> keyStrokesOf(const std::string& text, bool uppercaseDefault) {
  std::vector<KeyStroke> strokes;
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '\r') continue;
    const auto stroke = static_cast<unsigned char>(text[i]) < 0x80 ? keyStrokeOf(text[i], uppercaseDefault) : std::nullopt;
    if (!stroke) throw shared::SchemaError("无法输入字符“" + characterAt(text, i) + "”；只支持美式键盘上的字母、数字、空格、标点、换行与制表符，其他按键用 code 单独输入");
    strokes.push_back(*stroke);
  }
  return strokes;
}

/** 运行指定的帧数，运行结束才返回。 */
void runFrames(const ToolRequests& request, std::int64_t frames) { request("runtime.run", json{{"frames", frames}, {"wait", true}}); }

/** 按下并松开一个键，期间运行若干帧。 */
void tapKey(const ToolRequests& request, const std::string& code, std::int64_t downFrames, std::int64_t upFrames) {
  request("input.key", json{{"code", code}, {"down", true}});
  runFrames(request, downFrames);
  request("input.key", json{{"code", code}, {"down", false}});
  runFrames(request, upFrames);
}

/** 依次输入文字：每个字符点一次键，需要 Shift 的先按下 Shift、点完再松开。 */
void typeStrokes(const ToolRequests& request, const std::vector<KeyStroke>& strokes, std::int64_t downFrames, std::int64_t upFrames) {
  for (const auto& stroke : strokes) {
    if (!stroke.shift) {
      tapKey(request, stroke.code, downFrames, upFrames);
      continue;
    }
    request("input.key", json{{"code", SHIFT_CODE}, {"down", true}});
    try {
      tapKey(request, stroke.code, downFrames, upFrames);
    } catch (...) {
      request("input.key", json{{"code", SHIFT_CODE}, {"down", false}});
      throw;
    }
    request("input.key", json{{"code", SHIFT_CODE}, {"down", false}});
  }
}

/** 手柄按键：0 到 255 的掩码，或按键名数组。 */
std::int64_t padMask(const json* value) {
  if (value != nullptr && value->is_number_integer()) {
    const auto mask = value->get<std::int64_t>();
    if (mask >= 0 && mask <= 255) return mask;
  } else if (value != nullptr && value->is_array()) {
    std::int64_t mask = 0;
    for (const auto& item : *value) {
      std::string name = item.is_string() ? item.get<std::string>() : item.dump();
      std::ranges::transform(name, name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
      const auto bit = std::ranges::find_if(PAD_BITS, [&name](const auto& entry) { return entry.first == name; });
      if (!item.is_string() || bit == PAD_BITS.end()) throw shared::SchemaError("未知的手柄按键：" + (item.is_string() ? item.get<std::string>() : item.dump()) + "；可用的按键：a、b、select、start、up、down、left、right");
      mask |= bit->second;
    }
    return mask;
  }
  throw shared::SchemaError("buttons 必须是 0 到 255 的掩码，或按键名数组");
}

/** 手柄分段按键的一段：这段时间里按住的掩码与运行的帧数。 */
struct PadStep {
  std::int64_t buttons;
  std::int64_t frames;
};

/** 把 sequence 换成各段；格式不对时抛出参数错误，此时还没有碰模拟器。 */
std::vector<PadStep> padStepsOf(const json& sequence) {
  if (sequence.empty() || sequence.size() > MAX_PAD_STEPS) throw shared::SchemaError("sequence 要有 1 到 " + std::to_string(MAX_PAD_STEPS) + " 段");
  std::vector<PadStep> steps;
  for (const auto& item : sequence) {
    if (!item.is_object() || !item.contains("frames")) throw shared::SchemaError("sequence 的每一段都必须是 { buttons, frames } 对象");
    for (const auto& [name, value] : item.items()) {
      if (name != "buttons" && name != "frames") throw shared::SchemaError("sequence 的一段里只能有 buttons 与 frames，不认识 " + name);
    }
    const auto& frames = item.at("frames");
    if (!frames.is_number_integer() || frames.get<std::int64_t>() < 1 || frames.get<std::int64_t>() > MAX_PAD_STEP_FRAMES) throw shared::SchemaError("sequence 每一段的 frames 必须是 1 到 " + std::to_string(MAX_PAD_STEP_FRAMES) + " 的整数");
    const auto* buttons = item.contains("buttons") ? &item.at("buttons") : nullptr;
    steps.push_back(PadStep{padMask(buttons), frames.get<std::int64_t>()});
  }
  return steps;
}

/** 按 sequence 依次按住各段的按键并运行；hold 为假时最后松开，出错时也松开。 */
McpToolResult padSequence(const ToolRequests& request, const McpParams& params, std::int64_t port, const json& sequence) {
  if (params.find("buttons") != nullptr) throw shared::SchemaError("buttons 与 sequence 只能给一个");
  const auto steps = padStepsOf(sequence);
  const auto hold = params.optionalBoolean("hold", false);
  std::int64_t totalFrames = 0;
  try {
    for (const auto& step : steps) {
      request("input.pad", json{{"port", port}, {"buttons", step.buttons}});
      runFrames(request, step.frames);
      totalFrames += step.frames;
    }
  } catch (...) {
    request("input.pad", json{{"port", port}, {"buttons", 0}});
    throw;
  }
  if (!hold) request("input.pad", json{{"port", port}, {"buttons", 0}});
  return formatToolResult(json{{"kind", "pad"}, {"port", port}, {"steps", steps.size()}, {"frames", totalFrames}, {"held", hold}, {"mode", modeOf(request)}, {"cpu", cpuState(request)}});
}

McpToolResult keyInput(const ToolRequests& request, const McpParams& params, std::int64_t downFrames, std::int64_t upFrames) {
  if (const auto text = params.optionalString("text")) {
    if (params.find("code") != nullptr) throw shared::SchemaError("text 与 code 只能给一个");
    const auto textUpFrames = params.optionalInteger("upFrames", 1, 600).value_or(TEXT_UP_FRAMES);
    const auto typed = params.optionalBoolean("enter", false) ? *text + "\n" : *text;
    // 先检查整段文字，有无法输入的字符时不碰模拟器。
    keyStrokesOf(typed, false);
    const auto status = request("runtime.status");
    const auto strokes = keyStrokesOf(typed, isUppercaseDefault(status.value("machine", std::string())));
    typeStrokes(request, strokes, downFrames, textUpFrames);
    return formatToolResult(json{{"kind", "key"}, {"text", *text}, {"keys", strokes.size()}, {"mode", modeOf(request)}, {"cpu", cpuState(request)}});
  }
  const auto code = params.requireString("code");
  const auto action = params.enumOr("action", {"tap", "down", "up"}, "tap");
  if (action == "tap") tapKey(request, code, downFrames, upFrames);
  else request("input.key", json{{"code", code}, {"down", action == "down"}});
  return formatToolResult(json{{"kind", "key"}, {"code", code}, {"action", action}, {"mode", modeOf(request)}, {"cpu", cpuState(request)}});
}

McpToolResult padInput(const ToolRequests& request, const McpParams& params, std::int64_t downFrames, std::int64_t upFrames) {
  const auto port = params.optionalInteger("port", 0, 7).value_or(0);
  if (const auto* sequence = params.optionalArray("sequence")) return padSequence(request, params, port, *sequence);
  const auto buttons = padMask(params.find("buttons"));
  request("input.pad", json{{"port", port}, {"buttons", buttons}});
  if (params.optionalBoolean("hold", false)) return formatToolResult(json{{"kind", "pad"}, {"port", port}, {"buttons", buttons}, {"held", true}, {"mode", modeOf(request)}});
  runFrames(request, downFrames);
  request("input.pad", json{{"port", port}, {"buttons", 0}});
  runFrames(request, upFrames);
  return formatToolResult(json{{"kind", "pad"}, {"port", port}, {"buttons", buttons}, {"held", false}, {"mode", modeOf(request)}, {"cpu", cpuState(request)}});
}

McpToolResult inputTool(const ToolRequests& request, const McpParams& params) {
  const auto kind = params.optionalEnum("kind", {"key", "pad", "familyKeyboard", "releaseAll"});
  if (!kind) throw shared::SchemaError("要给 kind：key、pad、familyKeyboard、releaseAll");
  const auto downFrames = params.optionalInteger("downFrames", 1, 600).value_or(KEY_DOWN_FRAMES);
  const auto upFrames = params.optionalInteger("upFrames", 1, 600).value_or(KEY_UP_FRAMES);

  if (*kind == "key") return keyInput(request, params, downFrames, upFrames);
  if (*kind == "pad") return padInput(request, params, downFrames, upFrames);
  if (*kind == "familyKeyboard") {
    auto result = request("input.setFamilyKeyboard", json{{"connected", params.optionalBoolean("connected", true)}});
    result["mode"] = modeOf(request);
    return formatToolResult(result);
  }
  request("input.releaseAll");
  return formatToolResult(json{{"kind", "releaseAll"}, {"mode", modeOf(request)}});
}

}  // namespace

std::vector<McpTool> buildInputTools(const Dispatcher& dispatch) {
  std::vector<McpTool> tools;
  tools.push_back(makeEmulatorTool(TOOL_INPUT, dispatch, inputTool));
  return tools;
}

}  // namespace ember::infra::debug
