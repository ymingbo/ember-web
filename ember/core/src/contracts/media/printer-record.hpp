/*
 * ------------------------------------------------------------------------
 * 名称：printer-record.hpp
 * 说明：media 契约：打印机输出的记录（本次运行以来输出的页数与最近一页的文件名）
 *       与用户选的打印机和纸。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-15
 * 备注：记录在模拟线程上更新、在请求线程上读取，
 *       实现自己保证线程安全；打印机默认不接，外壳启动时把保存的选择送来。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <string>

#include "contracts/hardware/printer-output.hpp"

namespace ember::contracts::media {

/** 打印机输出的记录。 */
struct PrinterRecordSnapshot {
  /** 已输出（已保存成文件）的页数。 */
  std::int64_t pages{0};
  /** 最近一页的文件名；还没有时为空。 */
  std::string lastFile;
  /** 图片保存的目录（读取时按首选项取当前值）。 */
  std::string directory;
  /** 用户选的打印机。 */
  hardware::PrinterModel model{hardware::PrinterModel::None};
  /** 用户选的纸。 */
  hardware::PrinterPaper paper{hardware::PrinterPaper::Narrow};
};

/** 打印机输出的记录与用户选的打印机。 */
class PrinterRecord {
 public:
  virtual ~PrinterRecord() = default;

  /** 当前的记录。 */
  [[nodiscard]] virtual PrinterRecordSnapshot snapshot() const = 0;

  /** 换用户选的打印机；各主机的打印机下一次访问并口时就按新的选择工作。 */
  virtual void setModel(hardware::PrinterModel model) = 0;

  /** 换用户选的纸；各主机的打印机从下一张纸起按新的选择工作。 */
  virtual void setPaper(hardware::PrinterPaper paper) = 0;
};

}  /* namespace ember::contracts::media */
