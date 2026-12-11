/*
 * ------------------------------------------------------------------------
 * 名称：rom-patch.hpp
 * 说明：ROM 补丁文件：IPS、BPS 两种格式的生成与应用，只处理字节，不碰文件。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：这里的补丁都不改变文件大小：生成时原件与修改后等长，应用时结果必须与原件等长，
 *       否则按补丁不合格处理（抛出 inspector.invalidPatch）。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <span>
#include <vector>

namespace ember::logic::inspector {

/** 补丁文件的格式。 */
enum class PatchFormat : std::uint8_t { Ips, Bps };

/** 按文件开头的标记认出补丁格式；认不出时抛出 inspector.invalidPatch。 */
[[nodiscard]] PatchFormat detectPatchFormat(std::span<const std::uint8_t> patch);

/**
 * 生成 IPS 补丁：把 original 改成 modified。
 * @throws shared::CoreError inspector.invalidPatch（两者不等长，或文件超过 IPS 能表示的 16 MiB）。
 */
[[nodiscard]] std::vector<std::uint8_t> createIps(std::span<const std::uint8_t> original, std::span<const std::uint8_t> modified);

/**
 * 生成 BPS 补丁：把 original 改成 modified，带三个 CRC-32 校验。
 * @throws shared::CoreError inspector.invalidPatch（两者不等长）。
 */
[[nodiscard]] std::vector<std::uint8_t> createBps(std::span<const std::uint8_t> original, std::span<const std::uint8_t> modified);

/**
 * 把补丁应用到 source，得到改好的内容；格式按文件开头的标记认。
 * @throws shared::CoreError inspector.invalidPatch（格式不对、越界、校验不符或结果大小变了）。
 */
[[nodiscard]] std::vector<std::uint8_t> applyPatch(std::span<const std::uint8_t> source, std::span<const std::uint8_t> patch);

}  // namespace ember::logic::inspector
