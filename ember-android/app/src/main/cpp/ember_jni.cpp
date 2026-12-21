/*
 * Ember 安卓版 JNI 绑定：把 ember_web_api 的 C 接口暴露给 Kotlin。
 *
 * 与 Web 版共用同一套 C API（ember_web_api.cpp），行为与 Web 版一致；
 * JNI 只做参数转换：句柄用 jlong 传指针，镜像数据用 jbyteArray 传入，
 * 帧缓冲用 ember_copy_framebuffer 直接拷进 jbyteArray（不暴露内存指针）。
 */

#include <jni.h>
#include <cstdint>
#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

/* 🔴 2026-12-19 原生崩溃记录。
 *
 * 起因：先生报「步步高调用游戏软件、游戏中断开手柄会闪退」。
 * 这种闪退可能发生在 C++ 里（手柄按键 → ember_set_controller → 核心机器对象），
 * Java 层的 try/catch 和 setDefaultUncaughtExceptionHandler **完全看不到**，
 * 现场只会剩一句「应用已停止」。
 *
 * 下面装一个信号处理器，把这些致命信号写进 ember-diag.log：
 *   SIGSEGV 段错误 / SIGABRT abort / SIGBUS 对齐或总线错误 / SIGFPE 算术异常
 *
 * 约束：信号处理器里**不能**用 malloc、JNI、std::string 等非 async-signal-safe 的东西，
 * 否则崩在信号里会无限递归。所以这里只用 write() + 预格式化的字符缓冲，
 * 堆栈**不在此处取**：NDK 的 execinfo.h 不提供 backtrace（Bionic 未实现），
 * 而 libunwind 的 unw_step 并非 async-signal-safe，在信号里展开栈很容易二次崩溃。
 * 真正需要堆栈时用系统 tombstone（/data/tombstones）配合 addr2line 还原。
 * 写完把信号重新抛给默认处理器，保证系统正常回收进程（不吞掉 ANR 机制）。
 */

#include <csignal>
#include <cstdio>
#include <unistd.h>
#include <fcntl.h>

#include "platform/web/ember_web_api.hpp"

namespace {

/* 日志文件路径：由 Kotlin 在 ember_native_set_crash_log() 里传进来。
   用固定长度数组而不是 std::string —— 信号处理器里不能碰堆。 */
char g_crashLogPath[512] = {0};

/* 出问题的信号号（只记最近一次，用于崩溃后回写上下文）。 */
volatile std::sig_atomic_t g_lastSignal = 0;

/* async-signal-safe 的整数转字符串（不用 snprintf 也能写，但 snprintf 在 bionic 上是安全的；
   这里手写一份避免任何实现差异）。 */
void appendInt(char* buf, int* pos, int value) {
  char tmp[16];
  int n = 0;
  if (value < 0) { buf[(*pos)++] = '-'; value = -value; }
  if (value == 0) tmp[n++] = '0';
  while (value > 0) { tmp[n++] = static_cast<char>('0' + value % 10); value /= 10; }
  while (n > 0) buf[(*pos)++] = tmp[--n];
}

void appendStr(char* buf, int* pos, const char* s) {
  while (*s != '\0' && *pos < 900) buf[(*pos)++] = *s++;
}

/* 收到致命信号：同步写文件 + 立即 fsync，然后把信号交还默认处理。 */
void CrashHandler(int sig, siginfo_t* info, void* /*uc*/) {
  g_lastSignal = sig;

  if (g_crashLogPath[0] != '\0') {
    /* O_APPEND | O_CREAT：不 malloc、不 std::string，纯系统调用。 */
    int fd = ::open(g_crashLogPath, O_WRONLY | O_CREAT | O_APPEND, 0600);
    if (fd >= 0) {
      char buf[1024];
      int p = 0;
      appendStr(buf, &p, "\n[NATIVE-CRASH] signal=");
      appendInt(buf, &p, sig);
      appendStr(buf, &p, " (");
      switch (sig) {
        case SIGSEGV: appendStr(buf, &p, "SIGSEGV"); break;
        case SIGABRT: appendStr(buf, &p, "SIGABRT"); break;
        case SIGBUS:  appendStr(buf, &p, "SIGBUS"); break;
        case SIGFPE:  appendStr(buf, &p, "SIGFPE"); break;
        case SIGILL:  appendStr(buf, &p, "SIGILL"); break;
        default:      appendStr(buf, &p, "SIG?"); break;
      }
      appendStr(buf, &p, ") addr=");
      /* 出错地址是最关键的信息：能从它判断是空指针还是野指针。 */
      appendInt(buf, &p, info != nullptr ? reinterpret_cast<long long>(info->si_addr) & 0xFFFFFFFF : 0);
      appendStr(buf, &p, "\n");
      (void)::write(fd, buf, static_cast<size_t>(p));

      /* 崩溃地址已在上面写过（addr=），足以区分空指针/野指针。
         堆栈交给系统 tombstone，不在信号里展开（见文件头注释）。 */
      (void)::fsync(fd);   // 进程马上要死，必须立刻落盘
      ::close(fd);
    }
  }

  /* 交还系统默认处理器：先把信号恢复成默认，再重新 raise，
     这样系统才能正常生成 tombstone、正常回收进程。
     **不要**在这里调用 exit() —— 那会跳过系统的崩溃上报流程，
     ANR/崩溃统计全乱，而且可能卡在 atexit 里再也不退。 */
  ::signal(sig, SIG_DFL);
  ::raise(sig);
}

/* 安装处理器。用 sigaction 而不是 signal()：要 SA_SIGINFO 才能拿到出错地址。 */
void InstallCrashHandler() {
  struct sigaction sa;
  std::memset(&sa, 0, sizeof(sa));
  sa.sa_sigaction = CrashHandler;
  sa.sa_flags = SA_SIGINFO | SA_ONSTACK;   // ONSTACK：栈溢出时切备用栈，否则处理器自己也会崩
  sigemptyset(&sa.sa_mask);
  ::sigaction(SIGSEGV, &sa, nullptr);
  ::sigaction(SIGABRT, &sa, nullptr);
  ::sigaction(SIGBUS, &sa, nullptr);
  ::sigaction(SIGFPE, &sa, nullptr);
  ::sigaction(SIGILL, &sa, nullptr);
}

}  // namespace

namespace {

inline EmberEmulator* emu(jlong handle) {
  return reinterpret_cast<EmberEmulator*>(handle);
}

/* jbyteArray -> std::vector 拷贝（镜像数据一次性传入，不需要零拷贝）。 */
inline bool to_vector(JNIEnv* env, jbyteArray array, std::vector<std::uint8_t>* out) {
  if (array == nullptr) return false;
  const jsize size = env->GetArrayLength(array);
  if (size <= 0) return false;
  out->resize(static_cast<std::size_t>(size));
  env->GetByteArrayRegion(array, 0, size, reinterpret_cast<jbyte*>(out->data()));
  return true;
}

}  // namespace

extern "C" {

/* 库加载即装信号处理器。放这里而不是等 Kotlin 调 ——
   崩溃可能发生在第一次调用之前，早装早有用。 */
JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* /*vm*/, void* /*reserved*/) {
  InstallCrashHandler();
  return JNI_VERSION_1_6;
}

/* Kotlin 在 Diag.init 之后把日志文件路径告诉这里。
   用 strncpy 填固定缓冲，避免信号处理器里访问堆。 */
JNIEXPORT void JNICALL
Java_com_ymingbo_ember_EmberNative_nativeSetCrashLog(JNIEnv* env, jobject, jstring path) {
  if (path == nullptr) return;
  const char* c = env->GetStringUTFChars(path, nullptr);
  if (c != nullptr) {
    std::strncpy(g_crashLogPath, c, sizeof(g_crashLogPath) - 1);
    g_crashLogPath[sizeof(g_crashLogPath) - 1] = '\0';
    env->ReleaseStringUTFChars(path, c);
  }
}

JNIEXPORT jlong JNICALL
Java_com_ymingbo_ember_EmberNative_nativeCreate(JNIEnv* env, jobject, jstring pluginDirectory) {
  const char* directory = env->GetStringUTFChars(pluginDirectory, nullptr);
  EmberEmulator* emu = ember_create_with_plugin_dir(directory);
  env->ReleaseStringUTFChars(pluginDirectory, directory);
  return reinterpret_cast<jlong>(emu);
}

JNIEXPORT void JNICALL
Java_com_ymingbo_ember_EmberNative_nativeDestroy(JNIEnv*, jobject, jlong handle) {
  ember_destroy(emu(handle));
}

JNIEXPORT jstring JNICALL
Java_com_ymingbo_ember_EmberNative_nativeGetError(JNIEnv* env, jobject, jlong handle) {
  const char* message = ember_get_error(emu(handle));
  return env->NewStringUTF(message ? message : "");
}

/* ------------------------------------------------------------ 机器 */

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeLoadRomAsMachine(JNIEnv* env, jobject, jlong handle,
                                                          jbyteArray rom, jstring machine) {
  std::vector<std::uint8_t> data;
  if (!to_vector(env, rom, &data)) return -1;
  const char* name = env->GetStringUTFChars(machine, nullptr);
  const jint result = ember_load_rom_as_machine(emu(handle), data.data(), data.size(), name);
  env->ReleaseStringUTFChars(machine, name);
  return result;
}

/* FC 卡带模式：核心按 mapper 号 + PRG 大小自动分流机型。 */
JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeLoadRom(JNIEnv* env, jobject, jlong handle, jbyteArray rom) {
  std::vector<std::uint8_t> data;
  if (!to_vector(env, rom, &data)) return -1;
  return ember_load_rom(emu(handle), data.data(), data.size());
}

JNIEXPORT void JNICALL
Java_com_ymingbo_ember_EmberNative_nativePowerOn(JNIEnv*, jobject, jlong handle) {
  ember_power_on(emu(handle));
}

JNIEXPORT void JNICALL
Java_com_ymingbo_ember_EmberNative_nativePowerOff(JNIEnv*, jobject, jlong handle) {
  ember_power_off(emu(handle));
}

/* 暂停 / 继续。
 *
 * 核心侧 ember_pause / ember_resume 早就有（ember_web_api.cpp:509-510），
 * 只是安卓这条链路一直没导出 —— Web 版控制面板第一行是「开机|关机 / 暂停|继续 / 复位」
 * 三颗键，安卓少了「暂停|继续」，等于整块功能缺失。
 *
 * 注意：pause 不影响机器电源，也不影响纹理内容 —— 只是让帧循环不再推进。
 * 所以暂停时画面停在最后一帧（跟 Web 版一致），音频环要单独清，
 * 否则继续后会先播一段暂停期间攒下的旧采样。 */
JNIEXPORT void JNICALL
Java_com_ymingbo_ember_EmberNative_nativePause(JNIEnv*, jobject, jlong handle) {
  ember_pause(emu(handle));
}

JNIEXPORT void JNICALL
Java_com_ymingbo_ember_EmberNative_nativeResume(JNIEnv*, jobject, jlong handle) {
  ember_resume(emu(handle));
}

JNIEXPORT void JNICALL
Java_com_ymingbo_ember_EmberNative_nativeReset(JNIEnv*, jobject, jlong handle) {
  ember_reset(emu(handle));
}

JNIEXPORT jboolean JNICALL
Java_com_ymingbo_ember_EmberNative_nativeIsPoweredOn(JNIEnv*, jobject, jlong handle) {
  return ember_is_powered_on(emu(handle)) != 0;
}

JNIEXPORT jboolean JNICALL
Java_com_ymingbo_ember_EmberNative_nativeIsRunning(JNIEnv*, jobject, jlong handle) {
  return ember_is_running(emu(handle)) != 0;
}

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeHasKeyboard(JNIEnv*, jobject, jlong handle) {
  return ember_has_keyboard(emu(handle));
}

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeCheatAddGameGenie(JNIEnv* env, jobject, jlong handle, jstring code) {
  const char* text = env->GetStringUTFChars(code, nullptr);
  const int result = ember_cheat_add_game_genie(emu(handle), text);
  env->ReleaseStringUTFChars(code, text);
  return result;
}

JNIEXPORT void JNICALL
Java_com_ymingbo_ember_EmberNative_nativeCheatClear(JNIEnv*, jobject, jlong handle) {
  ember_cheat_clear(emu(handle));
}

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeCheatCount(JNIEnv*, jobject, jlong handle) {
  return ember_cheat_count(emu(handle));
}

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeHasMouse(JNIEnv*, jobject, jlong handle) {
  return ember_has_mouse(emu(handle));
}

// ============================================================================
// 扩展槽
// ============================================================================

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeHasSlots(JNIEnv*, jobject, jlong handle) {
  return ember_has_slots(emu(handle));
}

JNIEXPORT jstring JNICALL
Java_com_ymingbo_ember_EmberNative_nativeListSlots(JNIEnv* env, jobject, jlong handle) {
  const char* text = ember_list_slots(emu(handle));
  return env->NewStringUTF(text ? text : "[]");
}

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeInsertCard(JNIEnv* env, jobject, jlong handle, jint slot, jstring card) {
  const char* text = card ? env->GetStringUTFChars(card, nullptr) : nullptr;
  const int result = ember_insert_card(emu(handle), slot, text, nullptr);
  if (text) env->ReleaseStringUTFChars(card, text);
  return result;
}

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeInsertCardFile(JNIEnv* env, jobject, jlong handle, jint slot, jstring file) {
  const char* text = file ? env->GetStringUTFChars(file, nullptr) : nullptr;
  const int result = ember_insert_card(emu(handle), slot, nullptr, text);
  if (text) env->ReleaseStringUTFChars(file, text);
  return result;
}

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeRemoveCard(JNIEnv*, jobject, jlong handle, jint slot) {
  return ember_remove_card(emu(handle), slot);
}

JNIEXPORT jstring JNICALL
Java_com_ymingbo_ember_EmberNative_nativeListCardRoms(JNIEnv* env, jobject, jlong handle) {
  const char* text = ember_list_card_roms(emu(handle));
  return env->NewStringUTF(text ? text : "[]");
}

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeImportCardRom(JNIEnv* env, jobject, jlong handle, jstring fileName, jbyteArray data) {
  if (!data) return -1;
  const jsize size = env->GetArrayLength(data);
  if (size <= 0) return -1;
  std::vector<uint8_t> bytes(static_cast<size_t>(size));
  env->GetByteArrayRegion(data, 0, size, reinterpret_cast<jbyte*>(bytes.data()));
  const char* name = env->GetStringUTFChars(fileName, nullptr);
  const int result = ember_import_card_rom(emu(handle), name, bytes.data(), bytes.size());
  env->ReleaseStringUTFChars(fileName, name);
  return result;
}

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeHasPrinter(JNIEnv*, jobject, jlong handle) {
  return ember_has_printer(emu(handle));
}

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeHasTape(JNIEnv*, jobject, jlong handle) {
  return ember_has_tape(emu(handle));
}

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeHasYuxingModem(JNIEnv*, jobject, jlong handle) {
  return ember_has_yuxing_modem(emu(handle));
}

/* ------------------------------------------------------------ 画面 */

JNIEXPORT jlong JNICALL
Java_com_ymingbo_ember_EmberNative_nativeRunFrame(JNIEnv*, jobject, jlong handle) {
  return static_cast<jlong>(ember_run_frame(emu(handle)));
}

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeFrameWidth(JNIEnv*, jobject, jlong handle) {
  return static_cast<jint>(ember_get_frame_width(emu(handle)));
}

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeFrameHeight(JNIEnv*, jobject, jlong handle) {
  return static_cast<jint>(ember_get_frame_height(emu(handle)));
}

/* 帧缓冲拷进 out（RGBA 序，与 Android ARGB_8888 内存序一致），返回拷贝字节数；0 表示失败。 */
JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeCopyFramebuffer(JNIEnv* env, jobject, jlong handle,
                                                         jbyteArray out) {
  if (out == nullptr) return 0;
  const jsize capacity = env->GetArrayLength(out);
  if (capacity <= 0) return 0;
  /* 直接从核心帧缓冲拷进 jbyteArray（零中间缓冲、零堆分配）：核心帧缓冲是 RGBA，
     与 ANDROID_BITMAP_FORMAT_RGBA_8888 内存序同样是 R,G,B,A（NDK 文档明确）。 */
  const std::uint8_t* pixels = ember_get_framebuffer(emu(handle));
  if (pixels == nullptr) return 0;
  const std::size_t needed =
      static_cast<std::size_t>(ember_get_frame_width(emu(handle))) *
      static_cast<std::size_t>(ember_get_frame_height(emu(handle))) * 4;
  if (needed == 0 || needed > static_cast<std::size_t>(capacity)) return 0;
  env->SetByteArrayRegion(out, 0, static_cast<jsize>(needed),
                          reinterpret_cast<const jbyte*>(pixels));
  return static_cast<jint>(needed);
}

/* ------------------------------------------------------------ 输入 */

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeSendKey(JNIEnv* env, jobject, jlong handle,
                                                 jstring code, jboolean down) {
  const char* key = env->GetStringUTFChars(code, nullptr);
  const jint result = ember_send_key(emu(handle), key, down ? 1 : 0);
  env->ReleaseStringUTFChars(code, key);
  return result;
}

/* kind: 0 移动 1 按下 2 抬起 3 滚轮 4 离开；未捕获时 x/y 为绝对坐标，捕获时传 -1 并用 dx/dy。 */
/*
 * 手柄按键。port 1/2 对应机器上的两个手柄口，buttons 是 Web 版同款位掩码：
 * A=0x01 B=0x02 SELECT=0x04 START=0x08 UP=0x10 DOWN=0x20 LEFT=0x40 RIGHT=0x80。
 *
 * 核心侧 ember_set_controller1/2 直接转给 machine->setButtons(port, buttons)，
 * 与 Web 版 `Emulator::setController1/2` 是同一条路径，所以按住/松开的行为
 * （含裕兴学习机把按键转交键盘的逻辑）完全一致，JNI 里不需要另做状态机。
 * 前端只维护当前按下的位集合：按下 |= mask，松开 &= ~mask。
 */
JNIEXPORT void JNICALL
Java_com_ymingbo_ember_EmberNative_nativeSetController(JNIEnv*, jobject, jlong handle, jint port,
                                                       jint buttons) {
  const auto mask = static_cast<std::uint8_t>(buttons & 0xFF);
  /* 返回 0 成功。单口机型（bbg/sb97/cec/bung/apple2/apple2e）给 2 号口会返回 1，
     表示「这个机型没有 2 号手柄」—— 属正常情况，Kotlin 侧忽略即可。
     核心侧已包 catchAll，这里不会再抛异常穿过 JNI 边界。 */
  if (port == 1) {
    ember_set_controller1(emu(handle), mask);
  } else if (port == 2) {
    ember_set_controller2(emu(handle), mask);
  }
}

/* 当前机型有几个手柄口（1 或 2）。界面据此只渲染真实存在的口。 */
JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativePadPortCount(JNIEnv*, jobject, jlong handle) {
  return ember_pad_port_count(emu(handle));
}

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeSendMouse(JNIEnv*, jobject, jlong handle, jint kind,
                                                   jint x, jint y, jint dx, jint dy, jint buttons,
                                                   jint wheel) {
  return ember_send_mouse(emu(handle), kind, static_cast<double>(x), static_cast<double>(y),
                          static_cast<double>(dx), static_cast<double>(dy),
                          static_cast<std::uint8_t>(buttons), static_cast<double>(wheel));
}

JNIEXPORT void JNICALL
Java_com_ymingbo_ember_EmberNative_nativeReleaseInput(JNIEnv*, jobject, jlong handle) {
  ember_release_input(emu(handle));
}

/* ------------------------------------------------------------ 软驱 */

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeFloppyDriveCount(JNIEnv*, jobject, jlong handle) {
  return static_cast<jint>(ember_floppy_drive_count(emu(handle)));
}

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeFloppyInsert(JNIEnv* env, jobject, jlong handle,
                                                      jint index, jbyteArray image,
                                                      jboolean writeProtected, jstring name) {
  std::vector<std::uint8_t> data;
  if (!to_vector(env, image, &data)) return -1;
  const char* label = env->GetStringUTFChars(name, nullptr);
  const jint result = ember_floppy_insert(emu(handle), static_cast<unsigned>(index), data.data(),
                                          data.size(), writeProtected ? 1 : 0, label);
  env->ReleaseStringUTFChars(name, label);
  return result;
}

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeFloppyEject(JNIEnv*, jobject, jlong handle, jint index) {
  return ember_floppy_eject(emu(handle), static_cast<unsigned>(index));
}

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeFloppyInserted(JNIEnv*, jobject, jlong handle,
                                                        jint index) {
  return ember_floppy_inserted(emu(handle), static_cast<unsigned>(index));
}

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeFloppyModified(JNIEnv*, jobject, jlong handle,
                                                        jint index) {
  return ember_floppy_modified(emu(handle), static_cast<unsigned>(index));
}

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeFloppyMotorRunning(JNIEnv*, jobject, jlong handle,
                                                            jint index) {
  return ember_floppy_motor_running(emu(handle), static_cast<unsigned>(index));
}

/**
 * 软驱写入活动计数：单调递增，界面比较相邻两次的值判断「这一刻在写盘」。
 * 用于触发磁盘写入音效 —— 与 Web 版 hooks/useEmulator.ts 用的是同一个接口。
 */
JNIEXPORT jlong JNICALL
Java_com_ymingbo_ember_EmberNative_nativeFloppyWrites(JNIEnv*, jobject, jlong handle,
                                                      jint index) {
  return static_cast<jlong>(ember_floppy_writes(emu(handle), static_cast<unsigned>(index)));
}

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeFloppyWriteProtected(JNIEnv*, jobject, jlong handle,
                                                              jint index) {
  return ember_floppy_write_protected(emu(handle), static_cast<unsigned>(index));
}

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeFloppySetWriteProtected(JNIEnv*, jobject, jlong handle,
                                                                 jint index, jboolean on) {
  return ember_floppy_set_write_protected(emu(handle), static_cast<unsigned>(index), on ? 1 : 0);
}

/* ------------------------------------------------------------ 音频 */

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeAudioSampleRate(JNIEnv*, jobject, jlong handle) {
  return static_cast<jint>(ember_get_audio_sample_rate(emu(handle)));
}

/* 机型场频（Hz，如 PAL 50.007）：跑帧节奏必须跟它走，写死 60 会让画面与声音都快 20%。 */
JNIEXPORT jdouble JNICALL
Java_com_ymingbo_ember_EmberNative_nativeGetFps(JNIEnv*, jobject, jlong handle) {
  return static_cast<jdouble>(ember_get_fps(emu(handle)));
}

/* 音频采样拷进 out（float32 单声道/立体声按核心返回），返回采样数。 */
JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeCopyAudioSamples(JNIEnv* env, jobject, jlong handle,
                                                          jfloatArray out) {
  if (out == nullptr) return 0;
  const jsize capacity = env->GetArrayLength(out);
  if (capacity <= 0) return 0;
  /* 采样取到栈上缓冲再拷进数组（每帧约 800 个采样，栈缓冲足够，避免每帧堆分配）。 */
  float scratch[4096];
  const std::size_t limit = std::min<std::size_t>(static_cast<std::size_t>(capacity), 4096);
  const std::size_t got = ember_get_audio_samples(emu(handle), scratch, static_cast<int>(limit));
  if (got == 0) return 0;
  env->SetFloatArrayRegion(out, 0, static_cast<jsize>(got), scratch);
  return static_cast<jint>(got);
}

/* ------------------------------------------------------------ 裕兴 Modem */

JNIEXPORT void JNICALL
Java_com_ymingbo_ember_EmberNative_nativeModemEnable(JNIEnv*, jobject, jlong handle,
                                                     jboolean enabled) {
  ember_modem_enable(emu(handle), enabled ? 1 : 0);
}

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeModemTakeSent(JNIEnv*, jobject, jlong handle) {
  return ember_modem_take_sent(emu(handle));
}

JNIEXPORT jboolean JNICALL
Java_com_ymingbo_ember_EmberNative_nativeModemReceive(JNIEnv*, jobject, jlong handle, jint value) {
  return ember_modem_receive(emu(handle), value) != 0;
}

/* 来电帧（去掉 0x60 0x08 头之后的负载）喂给核心的来电通道。 */
JNIEXPORT jboolean JNICALL
Java_com_ymingbo_ember_EmberNative_nativeModemReceiveCall(JNIEnv* env, jobject, jlong handle,
                                                          jbyteArray payload) {
  std::vector<std::uint8_t> data;
  if (!to_vector(env, payload, &data)) return false;
  return ember_modem_receive_call(emu(handle), data.data(), data.size()) != 0;
}

/* 读回软驱里的镜像（写盘校验用）；返回拷贝字节数，0 表示没有盘片。 */
JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeFloppyGetImage(JNIEnv* env, jobject, jlong handle,
                                                        jint index, jbyteArray out) {
  if (out == nullptr) return 0;
  std::size_t size = 0;
  const std::uint8_t* image = ember_floppy_get_image(emu(handle), static_cast<unsigned>(index), &size);
  if (image == nullptr || size == 0) return 0;
  if (env->GetArrayLength(out) < static_cast<jsize>(size)) return 0;
  env->SetByteArrayRegion(out, 0, static_cast<jsize>(size), reinterpret_cast<const jbyte*>(image));
  return static_cast<jint>(size);
}

/* ------------------------------------------------------------ 存档 */

JNIEXPORT jbyteArray JNICALL
Java_com_ymingbo_ember_EmberNative_nativeSaveState(JNIEnv* env, jobject, jlong handle) {
  std::size_t size = 0;
  std::uint8_t* data = ember_save_state(emu(handle), &size);
  /* 失败原因不用在这里另存一份：核心的 catchAll 已经把异常写进 ember_get_error，
     界面失败时直接调 nativeGetError 就能拿到原文。
     返回 nullptr 只是「这次没拿到数据」。 */
  if (data == nullptr || size == 0) return nullptr;
  jbyteArray out = env->NewByteArray(static_cast<jsize>(size));
  if (out != nullptr) {
    env->SetByteArrayRegion(out, 0, static_cast<jsize>(size),
                            reinterpret_cast<const jbyte*>(data));
  }
  delete[] data;   // 核心用 new uint8_t[] 分配
  return out;
}

JNIEXPORT jboolean JNICALL
Java_com_ymingbo_ember_EmberNative_nativeLoadState(JNIEnv* env, jobject, jlong handle,
                                                   jbyteArray state) {
  std::vector<std::uint8_t> data;
  if (!to_vector(env, state, &data)) return false;
  return ember_load_state(emu(handle), data.data(), data.size()) != 0;
}

/* ------------------------------------------------------------ 打印机 */

JNIEXPORT jlong JNICALL
Java_com_ymingbo_ember_EmberNative_nativePrinterPagesOutput(JNIEnv*, jobject, jlong handle) {
  return static_cast<jlong>(ember_printer_pages_output(emu(handle)));
}

JNIEXPORT jlong JNICALL
Java_com_ymingbo_ember_EmberNative_nativePrinterPageRevision(JNIEnv*, jobject, jlong handle) {
  return static_cast<jlong>(ember_printer_page_revision(emu(handle)));
}

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativePrinterPageHasContent(JNIEnv*, jobject, jlong handle) {
  return ember_printer_page_has_content(emu(handle));
}

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativePrinterPageSaved(JNIEnv*, jobject, jlong handle) {
  return ember_printer_page_saved(emu(handle));
}

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativePrinterHeadOffset(JNIEnv*, jobject, jlong handle) {
  return ember_printer_head_offset(emu(handle));
}

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativePrinterActivity(JNIEnv*, jobject, jlong handle) {
  return static_cast<jint>(ember_printer_activity(emu(handle)));
}

JNIEXPORT void JNICALL
Java_com_ymingbo_ember_EmberNative_nativePrinterFlushPage(JNIEnv*, jobject, jlong handle) {
  ember_printer_flush_page(emu(handle));
}

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativePrinterGetModel(JNIEnv*, jobject, jlong handle) {
  return ember_printer_get_model(emu(handle));
}

JNIEXPORT void JNICALL
Java_com_ymingbo_ember_EmberNative_nativePrinterSetModel(JNIEnv*, jobject, jlong handle, jint model) {
  ember_printer_set_model(emu(handle), model);
}

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativePrinterGetPaper(JNIEnv*, jobject, jlong handle) {
  return ember_printer_get_paper(emu(handle));
}

JNIEXPORT void JNICALL
Java_com_ymingbo_ember_EmberNative_nativePrinterSetPaper(JNIEnv*, jobject, jlong handle, jint paper) {
  ember_printer_set_paper(emu(handle), paper);
}

/* 将指定打印页拷进 out，返回 [宽, 高, 字节数]。 */
JNIEXPORT jintArray JNICALL
Java_com_ymingbo_ember_EmberNative_nativePrinterGetPage(JNIEnv* env, jobject, jlong handle,
                                                       jint index, jbyteArray out) {
  unsigned width = 0, height = 0;
  std::size_t size = 0;
  if (index < 0) return nullptr;
  const std::uint8_t* page = ember_printer_get_page(emu(handle), index, &width, &height, &size);
  if (page == nullptr || size == 0) return nullptr;
  if (out != nullptr && env->GetArrayLength(out) >= static_cast<jsize>(size)) {
    env->SetByteArrayRegion(out, 0, static_cast<jsize>(size),
                            reinterpret_cast<const jbyte*>(page));
  }
  jintArray result = env->NewIntArray(3);
  jint values[3] = {static_cast<jint>(width), static_cast<jint>(height), static_cast<jint>(size)};
  env->SetIntArrayRegion(result, 0, 3, values);
  return result;
}

/* ------------------------------------------------------------ 磁带机 */

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeTapeLoad(JNIEnv* env, jobject, jlong handle,
                                                  jbyteArray data) {
  std::vector<std::uint8_t> bytes;
  if (!to_vector(env, data, &bytes)) return -1;
  return ember_tape_load(emu(handle), bytes.data(), bytes.size());
}

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeTapePlay(JNIEnv*, jobject, jlong handle) {
  return ember_tape_play(emu(handle));
}

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeTapeRecord(JNIEnv*, jobject, jlong handle) {
  return ember_tape_record(emu(handle));
}

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeTapeStop(JNIEnv*, jobject, jlong handle) {
  return ember_tape_stop(emu(handle));
}

JNIEXPORT void JNICALL
Java_com_ymingbo_ember_EmberNative_nativeTapeRewind(JNIEnv*, jobject, jlong handle) {
  ember_tape_rewind(emu(handle));
}

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeTapeIsLoaded(JNIEnv*, jobject, jlong handle) {
  return ember_tape_is_loaded(emu(handle));
}

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeTapeIsPlaying(JNIEnv*, jobject, jlong handle) {
  return ember_tape_is_playing(emu(handle));
}

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeTapeIsRecording(JNIEnv*, jobject, jlong handle) {
  return ember_tape_is_recording(emu(handle));
}

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeTapePosition(JNIEnv*, jobject, jlong handle) {
  return ember_tape_position(emu(handle));
}

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeTapeDuration(JNIEnv*, jobject, jlong handle) {
  return ember_tape_duration(emu(handle));
}

JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeTapeRecordingRate(JNIEnv*, jobject) {
  return static_cast<jint>(ember_tape_recording_rate());
}

/* 录音数据（int16 单声道）拷进 out，返回采样数。 */
JNIEXPORT jint JNICALL
Java_com_ymingbo_ember_EmberNative_nativeTapeGetRecording(JNIEnv* env, jobject, jlong handle,
                                                          jshortArray out) {
  if (out == nullptr) return 0;
  const jsize capacity = env->GetArrayLength(out);
  if (capacity <= 0) return 0;
  std::size_t samples = 0;
  const std::int16_t* data = ember_tape_get_recording(emu(handle), &samples);
  if (data == nullptr || samples == 0) return 0;
  const jsize count = static_cast<jsize>(std::min<std::size_t>(samples, capacity));
  env->SetShortArrayRegion(out, 0, count, reinterpret_cast<const jshort*>(data));
  return count;
}

}  // extern "C"
