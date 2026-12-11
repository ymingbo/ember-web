/*
 * ------------------------------------------------------------------------
 * 名称：disk-state-files.cpp
 * 说明：存档文件读写的实现，见 disk-state-files.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * ------------------------------------------------------------------------
 */

#include "infra/states/disk-state-files.hpp"

#include <cctype>
#include <fstream>
#include <stdexcept>
#include <utility>

#include "contracts/states/state-error.hpp"
#include "shared/errors/core-error.hpp"
#include "shared/i18n/i18n.hpp"

namespace ember::infra::states {

using ::ember::i18n::tr;
using ::ember::i18n::trf;

namespace api = contracts::states;
namespace fs = std::filesystem;

namespace {

/** 标识里只留字母、数字、短横线与点，其余换成下划线，用作目录名。 */
std::string safeName(const std::string& identity) {
  std::string name;
  for (const char c : identity) name.push_back(std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '-' || c == '.' ? c : '_');
  return name.empty() ? "unknown" : name;
}

fs::path toPath(const std::string& text) { return fs::path(std::u8string(text.begin(), text.end())); }

}  // namespace

DiskStateFiles::DiskStateFiles(fs::path root) : root_(std::move(root)) {}

std::string DiskStateFiles::slotPath(const std::string& identity, int slot) const {
  const auto text = (root_ / "states" / safeName(identity) / ("slot-" + std::to_string(slot) + ".es")).u8string();
  return std::string(text.begin(), text.end());
}

void DiskStateFiles::write(const std::string& path, std::span<const std::uint8_t> bytes) {
  try {
    const fs::path target = toPath(path);
    if (target.has_parent_path()) fs::create_directories(target.parent_path());
    fs::path temporary = target;
    temporary += ".tmp";
    {
      std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
      stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
      stream.flush();
      if (!stream) throw std::runtime_error(tr("无法写入文件"));
    }
    fs::rename(temporary, target);
  } catch (const std::exception& error) {
    throw shared::CoreError(api::ERROR_FILE_FAILED, trf("无法保存存档：{what}", {{"what", error.what()}}));
  }
}

std::optional<std::vector<std::uint8_t>> DiskStateFiles::read(const std::string& path, std::size_t maxBytes) {
  try {
    const fs::path target = toPath(path);
    std::error_code error;
    if (!fs::is_regular_file(target, error)) return std::nullopt;
    const auto size = fs::file_size(target);
    if (size > maxBytes) throw shared::CoreError(api::ERROR_FILE_FAILED, trf("存档文件太大：{value} 字节", {{"value", size}}));
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    std::ifstream stream(target, std::ios::binary);
    stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!stream) throw std::runtime_error(tr("无法读取文件"));
    return bytes;
  } catch (const shared::CoreError&) {
    throw;
  } catch (const std::exception& error) {
    throw shared::CoreError(api::ERROR_FILE_FAILED, trf("无法读取存档：{what}", {{"what", error.what()}}));
  }
}

}  // namespace ember::infra::states
