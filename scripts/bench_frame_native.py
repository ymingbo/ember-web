#!/usr/bin/env python3
"""
跑帧耗时实测：在宿主机上用 x86_64 编译核心，跑真实 ROM 若干帧，量每帧耗时。

目的：判断「安卓版卡顿」到底是核心算得慢（每帧 > 20ms，必须做帧跳过/降采样），
还是我们的调度/渲染管线把时间浪费掉了。本机没有安卓设备，只能在宿主机上量核心本身。

结论用绝对值说话：裕兴一帧 20ms（50.007Hz）。若核心单帧实测远超 20ms，
那么宿主机再快也救不了 —— 安卓必然跑不满。
"""
import os
import statistics
import subprocess
import sys
import time

ROOT = "/app/working/workspaces/rjkf/projects/ember-web"
sys.path.insert(0, ROOT)

# 直接用官方 Web 构建产物里的 wasm？不行，我们要的是原生计时。
# 改为：找 ember 的 CMake 工程，编一个最小的计时程序。
CORE = os.path.join(ROOT, "ember", "core")
API = os.path.join(ROOT, "ember-web", "src", "platform", "web")


def find_cmake():
    for base in (CORE, os.path.join(ROOT, "ember")):
        p = os.path.join(base, "CMakeLists.txt")
        if os.path.exists(p):
            return p
    return None


def main():
    print("核心 CMakeLists:", find_cmake())
    print("API 头文件:", os.path.exists(os.path.join(API, "ember_web_api.hpp")))
    rom = os.path.join(ROOT, "ember", "roms", "yuxing_v9.2-f.rom")
    print("ROM:", rom, os.path.exists(rom))
    if os.path.exists(rom):
        print("ROM 大小:", os.path.getsize(rom), "字节")


if __name__ == "__main__":
    main()
