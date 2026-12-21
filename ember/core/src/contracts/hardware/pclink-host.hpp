/*
 * ------------------------------------------------------------------------
 * 名称：pclink-host.hpp
 * 说明：硬件契约：PC 通讯电缆共享目录的宿主文件能力。PC 通讯电缆设备（学习机并口上的
 *       PC 服务端）把收到的文件调用落到电脑上的一个目录，本接口是它访问该目录的能力，
 *       由 infra 层用宿主文件系统实现；设备在模拟线程上调用，操作应当尽快返回。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-17
 * 备注：路径都是相对共享目录根部的 DOS 风格路径（反斜线分隔）；名字是 8.3 大写格式。
 *       出错码沿用 DOS/BBG 的值（0 成功、2 文件不存在、3 路径不存在、5 拒绝访问等），
 *       见 machines/bbg/docs/PC通讯协议.md。句柄与查找号都是非负整数，-1 表示无效。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <string>

namespace ember::contracts::hardware {

/** 共享目录里一个文件的信息（查找结果）。 */
struct PcLinkFileInfo {
  /** 8.3 格式的名字（主名 8 字节、扩展名 3 字节，空格补齐，共 11 字节，不含点）。 */
  std::string name;
  /** DOS 属性位（只读 1、隐藏 2、系统 4、卷标 8、目录 16、存档 32）。 */
  std::uint8_t attribute{0};
  /** DOS 打包时间（位 15-11 时、10-5 分、4-0 秒除 2）。 */
  std::uint16_t time{0};
  /** DOS 打包日期（位 15-9 年减 1980、8-5 月、4-0 日）。 */
  std::uint16_t date{0};
  /** 文件大小（字节）。 */
  std::uint32_t size{0};
};

/** 共享目录的宿主文件能力。设备经它把一个目录共享成学习机的一个盘。 */
class PcLinkHost {
 public:
  virtual ~PcLinkHost() = default;

  /** 共享目录是否已设置且可用；未设置时设备不应答文件调用。 */
  [[nodiscard]] virtual bool ready() const = 0;

  /** 最近一次操作的 DOS 出错码（0 成功）。 */
  [[nodiscard]] virtual int lastError() const = 0;

  /** 打开文件，write 为真表示可写；返回句柄，失败返回 -1。 */
  [[nodiscard]] virtual int open(const std::string& path, bool write) = 0;
  /** 建立（或截断）文件，返回句柄，失败返回 -1。 */
  [[nodiscard]] virtual int create(const std::string& path) = 0;
  /** 关闭句柄。 */
  virtual void close(int handle) = 0;
  /** 句柄打开时用的相对路径（改名时取旧路径）；无效句柄返回空串。 */
  [[nodiscard]] virtual std::string handlePath(int handle) const = 0;
  /** 读至多 count 字节，返回实际读到的字节数，失败返回 -1。 */
  [[nodiscard]] virtual int read(int handle, std::uint8_t* buffer, int count) = 0;
  /** 写 count 字节，返回实际写入的字节数，失败返回 -1。 */
  [[nodiscard]] virtual int write(int handle, const std::uint8_t* buffer, int count) = 0;
  /** 移动读写位置：method 0 从头、1 从当前、2 从尾；返回新位置，失败返回 -1。 */
  [[nodiscard]] virtual std::int64_t seek(int handle, std::int64_t offset, int method) = 0;
  /** 文件当前读写位置，失败返回 -1。 */
  [[nodiscard]] virtual std::int64_t tell(int handle) = 0;
  /** 文件大小（字节），失败返回 -1。 */
  [[nodiscard]] virtual std::int64_t fileSize(int handle) = 0;
  /** 把文件截断到当前位置（写长度为 0 的语义）。 */
  virtual bool truncate(int handle) = 0;
  /** 设置已打开文件的日期时间。 */
  virtual bool setDateTime(int handle, std::uint16_t time, std::uint16_t date) = 0;

  /** 删除文件。 */
  virtual bool remove(const std::string& path) = 0;
  /** 改名（同一目录内）。 */
  virtual bool rename(const std::string& from, const std::string& to) = 0;
  /** 建立目录。 */
  virtual bool makeDir(const std::string& path) = 0;
  /** 删除目录。 */
  virtual bool removeDir(const std::string& path) = 0;
  /** 路径是否存在且是目录。 */
  [[nodiscard]] virtual bool isDir(const std::string& path) = 0;
  /** 取文件属性，失败返回 -1。 */
  [[nodiscard]] virtual int attribute(const std::string& path) = 0;
  /** 设置文件属性。 */
  virtual bool setAttribute(const std::string& path, std::uint8_t attribute) = 0;

  /** 查找第一个匹配的文件，返回查找号（失败 -1），信息写入 info。attrMask 是要包含的属性位。 */
  [[nodiscard]] virtual int findFirst(const std::string& pattern, std::uint8_t attrMask, PcLinkFileInfo& info) = 0;
  /** 查找下一个，成功返回 true 并填 info，没有更多返回 false。 */
  virtual bool findNext(int find, PcLinkFileInfo& info) = 0;
  /** 结束查找。 */
  virtual void findClose(int find) = 0;

  /** 磁盘容量：每簇扇区、每扇区字节、空闲簇、总簇（按共享目录所在卷）。 */
  virtual void driveSize(std::uint16_t& sectorsPerCluster, std::uint16_t& bytesPerSector, std::uint16_t& freeClusters, std::uint16_t& totalClusters) = 0;
};

}  /* namespace ember::contracts::hardware */