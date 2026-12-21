/* 存档/读档链路验证：确认核心 ember_save_state 真的能产出字节块，
 * 且 ember_load_state 能读回去。用于排查「安卓点存档没反应」时区分
 * 「核心不产数据」还是「界面状态没刷新」。
 */
#include "platform/web/ember_web_api.hpp"
#include <cstdio>
#include <vector>

int main() {
  EmberEmulator* e = ember_create();
  if (!e) { printf("create: FAIL\n"); return 1; }

  /* 裕兴机型要求 ROM 恰好 1048576 字节（核心 hardware.invalidArgument 校验），
     所以这里造一份 1MB 的全零 ROM —— 内容不重要，只为把一份尺寸合法的 ROM 喂进去。 */
  std::vector<unsigned char> rom(1048576, 0);
  /* 用内置机型加载：桌面端没有 wasm 虚拟文件系统，走 mapper 插件会找不到插件。
     内置机型（fc）是编译进来的，不依赖插件目录。 */
  int rc = ember_load_rom_as_machine(e, rom.data(), rom.size(), "yuxingf");
  printf("load_rom_as_machine(yuxingf): rc=%d err=%s\n", rc, ember_get_error(e));
  if (rc != 0) return 2;

  ember_power_on(e);
  for (int i = 0; i < 10; i++) ember_run_frame(e);

  size_t n = 0;
  unsigned char* d = ember_save_state(e, &n);
  printf("save_state: ptr=%s size=%zu err=%s\n",
         d ? "ok" : "null", n, ember_get_error(e));
  if (!d || n == 0) { printf("RESULT: SAVE_FAIL\n"); return 3; }

  int lr = ember_load_state(e, d, n);
  printf("load_state: rc=%d err=%s\n", lr, ember_get_error(e));
  ember_free(d);

  /* 关机态再存一次：验证「未开机」是否也允许存档（Web 版是允许的） */
  ember_power_off(e);
  size_t n2 = 0;
  unsigned char* d2 = ember_save_state(e, &n2);
  printf("save_state(powered off): ptr=%s size=%zu err=%s\n",
         d2 ? "ok" : "null", n2, ember_get_error(e));
  if (d2) ember_free(d2);

  printf("RESULT: %s\n", lr == 1 ? "PASS" : "LOAD_FAIL");
  ember_destroy(e);
  return lr == 1 ? 0 : 4;
}
