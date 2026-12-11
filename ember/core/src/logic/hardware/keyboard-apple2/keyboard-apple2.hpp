/*
 * ------------------------------------------------------------------------
 * 名称：keyboard-apple2.hpp
 * 说明：苹果 II 类机器的 ASCII 键盘：按键产生 7 位 ASCII 码锁存下来，
 *       程序读 $C000 取走（位 7 为“还没读过”），访问 $C010 清除这个标志；
 *       键位按 PC 键盘的物理位置对应键位名。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-25
 * 备注：键盘有三种机型（构造时选定）：中华学习机（Apple2KeyboardModel::CecI）、
 *       苹果 II/II+（Apple2KeyboardModel::AppleII）与苹果 IIe（Apple2KeyboardModel::AppleIIe）。
 *       字母键：中华学习机与苹果 IIe 的大小写锁定打开时（上电默认打开）总是大写，关闭时按住 Shift 为大写；
 *       苹果 II/II+ 没有小写字形，字母总是大写，也没有大小写锁定键；
 *       Ctrl 与字母组合产生控制码；符号与数字：中华学习机与苹果 IIe 的 Ctrl 与 6、[ \ ] 和 Shift 的减号
 *       产生 $1E、$1B-$1D、$1F，其余数字与符号不变；苹果 II/II+ 的 Ctrl 把字符码的高两位清掉
 *       （与 $1F 相与）；
 *       Backspace 与左方向键都是 $08（苹果 IIe 的 Backspace 是 Delete 键，产生 $7F），右方向键 $15，
 *       上 $0B、下 $0A，Delete $7F，Enter $0D，Esc $1B，Tab $09；
 *       中华学习机的功能键键码固定：F1 $01（字母方式）、F2 $0C（拼音）、F3 $17（区位）、F4 $14、
 *       F5 $06（用户扩充）、F6 $1F（中文）、F7 $11（西文）、F8 $16（自检 TEST）、Pause $03（QUIT）；
 *       F7 也可以经 westernKeyDown 读到；苹果 II/II+ 与苹果 IIe 没有这些功能键，F1 到 F8 与 Pause 不是机器按键；
 *       Alt（左）与 Alt（右）是按键输入 0 与 1（开苹果与关苹果），Shift 也可以经 shiftDown 读到；
 *       苹果 IIe 的自动重复由 IOU 芯片完成：键按下后等 2 到 3 个 1/4 秒周期（约 534 到 801 ms，
 *       取决于按下时刻在周期里的位置）开始重复，之后每 4 帧（约 15 次/秒）重新锁存一次；
 *       周期由视频扫描器的计数决定，按下别的键则重新计时，全部松开则停止。
 *       只有接上调度器（attachRepeatTimer）的键盘按这个逻辑重复，并忽略输入事件的重复；
 *       没有接的键盘靠输入事件重复到来，每次都重新锁存一次，起到自动重复的作用；
 *       本模块不挂总线，由主机装配里的主板接到 $C000 一带。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "contracts/hardware/scheduler.hpp"
#include "contracts/hardware/scheduler-state.hpp"

namespace ember::logic::hardware {

/** 键盘的机型：中华学习机、苹果 II/II+（没有小写与中文功能键）或苹果 IIe（有小写，没有中文功能键）。 */
enum class Apple2KeyboardModel : std::uint8_t { CecI, AppleII, AppleIIe };

/** 苹果 II 类机器的键盘。 */
class KeyboardApple2 final : public contracts::hardware::EventListener {
 public:
  /** @param model 键盘的机型。 */
  explicit KeyboardApple2(Apple2KeyboardModel model = Apple2KeyboardModel::CecI) : model_(model) {}

  /** 自动重复的计时单位：视频扫描器每隔 16 帧给出一个 1/4 秒周期。 */
  static constexpr int QUARTER_SECOND_FRAMES = 16;
  /** 起始延迟：按下后经过这么多个 1/4 秒周期的边沿才开始重复。 */
  static constexpr int REPEAT_DELAY_EDGES = 3;
  /** 重复的间隔：每隔这么多帧重新锁存一次。 */
  static constexpr int REPEAT_INTERVAL_FRAMES = 4;

  /**
   * 接上调度器，键盘从此按苹果 IIe 的自动重复运行。
   * @param scheduler 调度器，必须活得比键盘长。
   * @param frameTicks 视频一帧的主时钟拍数（计数从时钟归零起自由运行）。
   */
  void attachRepeatTimer(contracts::hardware::Scheduler& scheduler, contracts::hardware::MasterTime frameTicks);

  void onEvent(contracts::hardware::MasterTime when, std::uint32_t tag) override;

  /**
   * 按下或松开一个键。
   * @param code 物理键位，取 KeyboardEvent.code，如 KeyA、Enter。
   * @param down 是否按下。
   * @return 键盘上有这个键位返回 true；没有时什么也不做，返回 false。
   */
  bool setKey(std::string_view code, bool down);

  /** $C000 读出的值：低 7 位是最后一个按键的 ASCII 码，位 7 为 1 表示还没被读过（按键标志）。 */
  [[nodiscard]] std::uint8_t data() const { return static_cast<std::uint8_t>(latch_ | (strobe_ ? 0x80U : 0U)); }

  /** 访问 $C010：清除按键标志。 */
  void clearStrobe() { strobe_ = false; }

  /** 现在是否有按键按着（不含 Shift、Ctrl、Alt、大小写锁定）。 */
  [[nodiscard]] bool anyKeyDown() const { return !down_.empty(); }

  /** 按键输入 0 与 1（开苹果与关苹果，对应左 Alt 与右 Alt）是否按下。 */
  [[nodiscard]] bool openApple() const { return openApple_; }
  [[nodiscard]] bool solidApple() const { return solidApple_; }

  /** Shift 是否按着。 */
  [[nodiscard]] bool shiftDown() const { return shiftLeft_ || shiftRight_; }

  /** “西文”键（F7）是否按着：复位时连着 $C063 读到，1.21 的 ROM 据此冷启动。 */
  [[nodiscard]] bool westernKeyDown() const;

  /** 大小写锁定是否打开。 */
  [[nodiscard]] bool capsLock() const { return capsLock_; }

  /** 松开全部按键（大小写锁定不变）。 */
  void releaseAll();

  /** 上电：清掉锁存的按键与标志，大小写锁定回到打开。 */
  void powerOn();

  /**
   * 键位名对应的 ASCII 码（用当前的 Shift、Ctrl 与大小写锁定状态）；没有这个键位返回 -1，供测试。
   */
  [[nodiscard]] int asciiFor(std::string_view code) const;

  /** 存档：锁存的按键、修饰键、按着的键与等待中的重复事件（接了调度器时）。 */
  void saveState(contracts::hardware::StateWriter& out) const {
    out.section(contracts::hardware::stateTag("KBA2"));
    out.u8(latch_);
    out.boolean(strobe_);
    out.boolean(capsLock_);
    out.boolean(shiftLeft_);
    out.boolean(shiftRight_);
    out.boolean(controlLeft_);
    out.boolean(controlRight_);
    out.boolean(openApple_);
    out.boolean(solidApple_);
    out.u32(static_cast<std::uint32_t>(down_.size()));
    for (const std::string& code : down_) out.text(code);
    out.boolean(scheduler_ != nullptr);
    if (scheduler_ != nullptr) contracts::hardware::saveEvent(out, *scheduler_, pending_);
  }

  /** 读档：调度器的时钟已经恢复、残留事件已清空之后调用。 */
  void loadState(contracts::hardware::StateReader& in) {
    in.section(contracts::hardware::stateTag("KBA2"));
    latch_ = in.u8();
    strobe_ = in.boolean();
    capsLock_ = in.boolean();
    shiftLeft_ = in.boolean();
    shiftRight_ = in.boolean();
    controlLeft_ = in.boolean();
    controlRight_ = in.boolean();
    openApple_ = in.boolean();
    solidApple_ = in.boolean();
    down_.resize(in.count(1024));
    for (std::string& code : down_) code = in.text();
    const bool hadScheduler = in.boolean();
    if (hadScheduler != (scheduler_ != nullptr)) throw contracts::hardware::StateReader::corrupt("键盘的自动重复设置与存档不同");
    pending_ = scheduler_ != nullptr ? contracts::hardware::loadEvent(in, *scheduler_, *this) : contracts::hardware::NO_EVENT;
  }

 private:
  /** 键盘的机型。 */
  Apple2KeyboardModel model_;
  std::uint8_t latch_{0};
  bool strobe_{false};
  bool capsLock_{true};
  bool shiftLeft_{false};
  bool shiftRight_{false};
  bool controlLeft_{false};
  bool controlRight_{false};
  bool openApple_{false};
  bool solidApple_{false};
  /** 按着的非修饰键。 */
  std::vector<std::string> down_;
  /** 自动重复用的调度器；空表示不按真机重复。 */
  contracts::hardware::Scheduler* scheduler_{nullptr};
  contracts::hardware::MasterTime frameTicks_{0};
  /** 等待中的重复事件。 */
  contracts::hardware::EventId pending_{contracts::hardware::NO_EVENT};

  /** 按下新键：从现在起重新计起始延迟。 */
  void restartRepeat();
  /** 停止重复并取消等待中的事件。 */
  void stopRepeat();
};

}  // namespace ember::logic::hardware
