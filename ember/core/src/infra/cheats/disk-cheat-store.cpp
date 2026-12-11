/*
 * ------------------------------------------------------------------------
 * 名称：disk-cheat-store.cpp
 * 说明：金手指文件读写的实现，见 disk-cheat-store.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * ------------------------------------------------------------------------
 */

#include "infra/cheats/disk-cheat-store.hpp"

#include <cctype>
#include <fstream>
#include <stdexcept>
#include <utility>

#include "contracts/cheats/cheat-error.hpp"
#include "shared/errors/core-error.hpp"
#include "shared/i18n/i18n.hpp"

namespace ember::infra::cheats {

using ::ember::i18n::tr;
using ::ember::i18n::trf;

namespace api = contracts::cheats;
namespace fs = std::filesystem;

namespace {

/** 标识里只留字母、数字、短横线与点，其余换成下划线，用作文件名。 */
std::string safeName(const std::string& identity) {
  std::string name;
  for (const char c : identity) name.push_back(std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '-' || c == '.' ? c : '_');
  return name.empty() ? "unknown" : name;
}

fs::path toPath(const std::string& text) { return fs::path(std::u8string(text.begin(), text.end())); }

/** 读整个文件；不存在时返回空；超过 maxBytes 抛出 cheats.fileFailed。 */
std::optional<std::string> readText(const fs::path& target, std::size_t maxBytes) {
  std::error_code error;
  if (!fs::is_regular_file(target, error)) return std::nullopt;
  const auto size = fs::file_size(target);
  if (size > maxBytes) throw shared::CoreError(api::ERROR_FILE_FAILED, trf("金手指文件太大：{value} 字节", {{"value", size}}));
  std::string text(static_cast<std::size_t>(size), '\0');
  std::ifstream stream(target, std::ios::binary);
  stream.read(text.data(), static_cast<std::streamsize>(text.size()));
  if (!stream) throw std::runtime_error(tr("无法读取文件"));
  return text;
}

/** 先写临时文件再改名，必要时先建目录。 */
void writeText(const fs::path& target, const std::string& text) {
  if (target.has_parent_path()) fs::create_directories(target.parent_path());
  fs::path temporary = target;
  temporary += ".tmp";
  {
    std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
    stream.write(text.data(), static_cast<std::streamsize>(text.size()));
    stream.flush();
    if (!stream) throw std::runtime_error(tr("无法写入文件"));
  }
  fs::rename(temporary, target);
}

}  // namespace

DiskCheatStore::DiskCheatStore(fs::path root) : root_(std::move(root)) {}

fs::path DiskCheatStore::gamePath(const std::string& identity) const { return root_ / (safeName(identity) + ".json"); }

std::optional<std::string> DiskCheatStore::loadGame(const std::string& identity) {
  try {
    return readText(gamePath(identity), 4U * 1024U * 1024U);
  } catch (const shared::CoreError&) {
    throw;
  } catch (const std::exception& error) {
    throw shared::CoreError(api::ERROR_FILE_FAILED, trf("无法读取金手指文件：{what}", {{"what", error.what()}}));
  }
}

void DiskCheatStore::saveGame(const std::string& identity, const std::string& text) {
  try {
    writeText(gamePath(identity), text);
  } catch (const std::exception& error) {
    throw shared::CoreError(api::ERROR_FILE_FAILED, trf("无法保存金手指：{what}", {{"what", error.what()}}));
  }
}

void DiskCheatStore::eraseGame(const std::string& identity) {
  try {
    std::error_code error;
    fs::remove(gamePath(identity), error);
    if (error) throw std::runtime_error(error.message());
  } catch (const std::exception& error) {
    throw shared::CoreError(api::ERROR_FILE_FAILED, trf("无法保存金手指：{what}", {{"what", error.what()}}));
  }
}

std::string DiskCheatStore::readFile(const std::string& path, std::size_t maxBytes) {
  try {
    auto text = readText(toPath(path), maxBytes);
    if (!text.has_value()) throw shared::CoreError(api::ERROR_FILE_FAILED, trf("文件不存在：{path}", {{"path", path}}));
    return *std::move(text);
  } catch (const shared::CoreError&) {
    throw;
  } catch (const std::exception& error) {
    throw shared::CoreError(api::ERROR_FILE_FAILED, trf("无法读取金手指文件：{what}", {{"what", error.what()}}));
  }
}

void DiskCheatStore::writeFile(const std::string& path, const std::string& text) {
  try {
    writeText(toPath(path), text);
  } catch (const std::exception& error) {
    throw shared::CoreError(api::ERROR_FILE_FAILED, trf("无法保存金手指：{what}", {{"what", error.what()}}));
  }
}

}  // namespace ember::infra::cheats
