/*
 * ------------------------------------------------------------------------
 * 名称：state-service.hpp
 * 说明：states 契约：即时存档服务：10 个存档槽与 .es 文件的存档、读档。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * 备注：可在任意线程调用；错误码见 state-error.hpp，数据类型由 schema/states.schema.json 生成。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ember::contracts::states {

/** 存档槽的个数。 */
inline constexpr int SLOT_COUNT = 10;

/** 一个存档槽的内容。 */
struct SlotRecord {
  int slot{0};
  bool used{false};
  /** 存档的时间（Unix 时间，秒）；空槽为 0。 */
  std::uint64_t savedAt{0};
  /** 存档时的帧号；空槽为 0。 */
  std::uint64_t frame{0};
};

/** 现在这台主机的全部存档槽。 */
struct SlotListing {
  /** 现在能不能存档与读档。 */
  bool supported{false};
  std::vector<SlotRecord> slots;
};

/** 导出到调试输出目录的结果。 */
struct ExportReport {
  std::string file;
  std::size_t size{0};
};

/** 即时存档服务。 */
class StateService {
 public:
  virtual ~StateService() = default;

  /** 现在这台主机（机型与卡带）的 10 个存档槽；不支持存档时都按空槽返回。 */
  virtual SlotListing slots() = 0;

  /** 把现在的状态存进一个槽（1 到 SLOT_COUNT）。@throws shared::CoreError states.*。 */
  virtual SlotRecord saveSlot(int slot) = 0;

  /** 读一个槽的存档。@throws shared::CoreError states.slotEmpty 等。 */
  virtual void loadSlot(int slot) = 0;

  /** 存成用户选定的文件。 */
  virtual void saveFile(const std::string& path) = 0;

  /** 读用户选定的文件。 */
  virtual void loadFile(const std::string& path) = 0;

  /** 存成调试输出目录下的文件。 */
  virtual ExportReport exportToOutput(const std::string& fileName) = 0;

  /** 读调试输出目录下的文件。 */
  virtual void importFromOutput(const std::string& fileName) = 0;
};

}  // namespace ember::contracts::states
