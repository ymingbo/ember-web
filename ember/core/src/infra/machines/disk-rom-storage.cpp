/*
 * ------------------------------------------------------------------------
 * 名称：disk-rom-storage.cpp
 * 说明：ROM 文件存取的磁盘实现。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-15
 * ------------------------------------------------------------------------
 */

#include "infra/machines/disk-rom-storage.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <map>
#include <string>

#include <nlohmann/json.hpp>

#include "contracts/machines/machines-error.hpp"
#include "shared/errors/core-error.hpp"
#include "shared/i18n/i18n.hpp"

namespace ember::infra::machines {

using ::ember::i18n::tr;
using ::ember::i18n::trf;

namespace api = contracts::machines;
namespace fs = std::filesystem;

namespace {

/** 保存过程中的临时文件的扩展名。 */
constexpr const char* TEMPORARY_SUFFIX = ".tmp";
/** 选用记录的文件名，放在 ROM 根目录下。 */
constexpr const char* SELECTION_FILE = "selection.json";
/** 机型的卡目录的名字，在机型的 ROM 目录下。 */
constexpr const char* CARD_DIRECTORY = "cards";

/** 名字是不是一个普通的名字：不含路径分隔符、不是 . 或 ..。 */
bool isPlainName(const std::string& name) { return !(name.empty() || name == "." || name == ".." || name.find_first_of("/\\:") != std::string::npos); }

/** 名字只能是一个普通的名字。 */
void requirePlainName(const std::string& name) {
  if (!isPlainName(name)) throw shared::CoreError(api::ERROR_ROM_ACCESS_FAILED, trf("不合法的名字：{name}", {{"name", name}}));
}

/** 文件的扩展名是不是 .rom（不分大小写）。 */
bool hasRomExtension(const fs::path& path) {
  const std::u8string extension = path.extension().u8string();
  return extension.size() == 4 && std::equal(extension.begin(), extension.end(), u8".rom", [](char8_t left, char8_t right) { return std::tolower(left) == std::tolower(right); });
}

fs::path toPath(const std::string& text) { return fs::path(std::u8string(text.begin(), text.end())); }

std::string fileNameOf(const fs::path& path) {
  const std::u8string name = path.filename().u8string();
  return std::string(name.begin(), name.end());
}

[[noreturn]] void accessFailed(const std::string& what, const fs::path& path) { throw shared::CoreError(api::ERROR_ROM_ACCESS_FAILED, what + "：" + fileNameOf(path)); }

/** 目录里的全部 .rom 文件（扩展名不分大小写），按文件名排序；目录不存在时为空。 */
std::vector<api::StoredRom> listRomFiles(const fs::path& directory) {
  std::vector<api::StoredRom> result;
  std::error_code error;
  if (!fs::is_directory(directory, error)) return result;
  for (fs::directory_iterator item(directory, error), end; !error && item != end; item.increment(error)) {
    std::error_code entryError;
    if (!item->is_regular_file(entryError) || entryError || !hasRomExtension(item->path())) continue;
    const auto size = item->file_size(entryError);
    if (entryError) continue;
    result.push_back({fileNameOf(item->path()), static_cast<std::int64_t>(size)});
  }
  if (error) throw shared::CoreError(api::ERROR_ROM_ACCESS_FAILED, trf("无法读取 ROM 目录：{directory}", {{"directory", fileNameOf(directory)}}));
  std::sort(result.begin(), result.end(), [](const api::StoredRom& left, const api::StoredRom& right) { return left.fileName < right.fileName; });
  return result;
}

/** 读出一个已确认存在的 ROM 文件的全部内容。 */
std::vector<std::uint8_t> readRomFile(const fs::path& file) {
  std::ifstream stream(file, std::ios::binary);
  if (!stream) accessFailed(tr("无法打开 ROM 文件"), file);
  std::error_code error;
  const auto size = fs::file_size(file, error);
  if (error) accessFailed(tr("无法读取 ROM 文件"), file);
  std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
  stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  if (stream.gcount() != static_cast<std::streamsize>(bytes.size())) accessFailed(tr("读取 ROM 文件时中断"), file);
  return bytes;
}

/** 把内容保存成 target（同名覆盖）：先写临时文件再改名，失败时原有的文件不变。 */
void writeRomFile(const fs::path& directory, const fs::path& target, const std::vector<std::uint8_t>& bytes) {
  if (target.extension() == TEMPORARY_SUFFIX) throw shared::CoreError(api::ERROR_ROM_ACCESS_FAILED, trf("不合法的文件名：{fileName}", {{"fileName", fileNameOf(target)}}));
  std::error_code error;
  fs::create_directories(directory, error);
  if (error) accessFailed(tr("无法创建 ROM 目录"), directory);
  fs::path temporary = target;
  temporary += TEMPORARY_SUFFIX;
  {
    std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
    stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    stream.flush();
    if (!stream) {
      stream.close();
      fs::remove(temporary, error);
      accessFailed(tr("无法写入 ROM 文件"), target);
    }
  }
  fs::rename(temporary, target, error);
  if (error) {
    fs::remove(temporary, error);
    accessFailed(tr("无法保存 ROM 文件"), target);
  }
}

}  // namespace

std::vector<std::uint8_t> DiskRomStorage::readSource(const std::string& path) const {
  const fs::path file = toPath(path);
  std::error_code error;
  const auto status = fs::status(file, error);
  if (error || !fs::exists(status)) throw shared::CoreError(api::ERROR_FILE_NOT_FOUND, trf("找不到文件：{path}", {{"path", path}}));
  if (!fs::is_regular_file(status)) throw shared::CoreError(api::ERROR_FILE_UNREADABLE, trf("不是普通文件：{path}", {{"path", path}}));
  const auto size = fs::file_size(file, error);
  if (error) throw shared::CoreError(api::ERROR_FILE_UNREADABLE, trf("无法读取文件：{path}", {{"path", path}}));
  if (size > MAX_FILE_SIZE) throw shared::CoreError(api::ERROR_ROM_INVALID, trf("文件超过 16 MB，不是 ROM：{path}", {{"path", path}}));

  std::ifstream stream(file, std::ios::binary);
  if (!stream) throw shared::CoreError(api::ERROR_FILE_UNREADABLE, trf("无法打开文件：{path}", {{"path", path}}));
  std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
  stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  if (stream.gcount() != static_cast<std::streamsize>(bytes.size())) throw shared::CoreError(api::ERROR_FILE_UNREADABLE, trf("读取文件时中断：{path}", {{"path", path}}));
  return bytes;
}

std::vector<std::string> DiskRomStorage::listSources(const std::string& directory) const {
  const fs::path folder = toPath(directory);
  std::error_code error;
  const auto status = fs::status(folder, error);
  if (error || !fs::exists(status)) throw shared::CoreError(api::ERROR_FILE_NOT_FOUND, trf("找不到目录：{directory}", {{"directory", directory}}));
  if (!fs::is_directory(status)) throw shared::CoreError(api::ERROR_FILE_UNREADABLE, trf("不是目录：{directory}", {{"directory", directory}}));

  std::vector<fs::path> files;
  // 子目录里的 .rom 也算；名为 cards 的目录放的是扩展卡 ROM，不是机型的启动 ROM，整个跳过
  fs::recursive_directory_iterator item(folder, fs::directory_options::skip_permission_denied, error);
  for (const fs::recursive_directory_iterator end; !error && item != end; item.increment(error)) {
    std::error_code entryError;
    if (item->is_directory(entryError) && !entryError) {
      std::string name = fileNameOf(item->path());
      std::transform(name.begin(), name.end(), name.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
      if (name == CARD_DIRECTORY) item.disable_recursion_pending();
      continue;
    }
    if (!item->is_regular_file(entryError) || entryError) continue;
    std::string extension = fileNameOf(item->path().extension());
    std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
    if (extension == ".rom") files.push_back(item->path());
  }
  if (error) throw shared::CoreError(api::ERROR_FILE_UNREADABLE, trf("无法读取目录：{directory}", {{"directory", directory}}));
  std::sort(files.begin(), files.end());

  std::vector<std::string> result;
  for (const fs::path& file : files) {
    const std::u8string text = file.u8string();
    result.emplace_back(text.begin(), text.end());
  }
  return result;
}

fs::path DiskRomStorage::directoryOf(const std::string& machine) const {
  requirePlainName(machine);
  return root_ / toPath(machine);
}

fs::path DiskRomStorage::cardDirectoryOf(const std::string& machine) const { return directoryOf(machine) / CARD_DIRECTORY; }

fs::path DiskRomStorage::fileOf(const std::string& machine, const std::string& fileName) const {
  requirePlainName(fileName);
  return directoryOf(machine) / toPath(fileName);
}

std::map<std::string, std::string> DiskRomStorage::readSelection() const {
  std::map<std::string, std::string> selection;
  std::ifstream stream(root_ / SELECTION_FILE, std::ios::binary);
  if (!stream) return selection;
  const nlohmann::json document = nlohmann::json::parse(stream, nullptr, false);
  if (!document.is_object()) return selection;
  for (const auto& [machine, fileName] : document.items()) {
    if (fileName.is_string()) selection[machine] = fileName.get<std::string>();
  }
  return selection;
}

void DiskRomStorage::writeSelection(const std::map<std::string, std::string>& selection) const {
  std::error_code error;
  fs::create_directories(root_, error);
  if (error) accessFailed(tr("无法创建 ROM 目录"), root_);
  const fs::path target = root_ / SELECTION_FILE;
  fs::path temporary = target;
  temporary += TEMPORARY_SUFFIX;
  {
    std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
    const std::string text = nlohmann::json(selection).dump(2);
    stream.write(text.data(), static_cast<std::streamsize>(text.size()));
    stream.flush();
    if (!stream) {
      stream.close();
      fs::remove(temporary, error);
      accessFailed(tr("无法写入选择记录"), target);
    }
  }
  fs::rename(temporary, target, error);
  if (error) {
    fs::remove(temporary, error);
    accessFailed(tr("无法保存选择记录"), target);
  }
}

std::optional<api::StoredRom> DiskRomStorage::find(const std::string& machine) const {
  requirePlainName(machine);
  const auto selection = readSelection();
  const auto chosen = selection.find(machine);
  if (chosen == selection.end() || !isPlainName(chosen->second)) return std::nullopt;
  std::error_code error;
  const fs::path file = directoryOf(machine) / toPath(chosen->second);
  if (!fs::is_regular_file(file, error) || error) return std::nullopt;
  const auto size = fs::file_size(file, error);
  if (error) return std::nullopt;
  return api::StoredRom{chosen->second, static_cast<std::int64_t>(size)};
}

std::vector<api::StoredRom> DiskRomStorage::list(const std::string& machine) const { return listRomFiles(directoryOf(machine)); }

std::vector<std::uint8_t> DiskRomStorage::load(const std::string& machine) const {
  const auto chosen = find(machine);
  if (!chosen) throw shared::CoreError(api::ERROR_NO_ROM, tr("这个机型还没有添加 ROM"));
  return loadFile(machine, chosen->fileName);
}

std::vector<std::uint8_t> DiskRomStorage::loadFile(const std::string& machine, const std::string& fileName) const {
  const fs::path file = fileOf(machine, fileName);
  std::error_code error;
  if (!fs::is_regular_file(file, error)) throw shared::CoreError(api::ERROR_ROM_FILE_NOT_FOUND, trf("这个机型的 ROM 目录里没有 {fileName}", {{"fileName", fileName}}));
  return readRomFile(file);
}

void DiskRomStorage::store(const std::string& machine, const std::string& fileName, const std::vector<std::uint8_t>& bytes) { writeRomFile(directoryOf(machine), fileOf(machine, fileName), bytes); }

std::vector<api::StoredRom> DiskRomStorage::listCards(const std::string& machine) const { return listRomFiles(cardDirectoryOf(machine)); }

std::vector<std::uint8_t> DiskRomStorage::loadCard(const std::string& machine, const std::string& fileName) const {
  requirePlainName(fileName);
  const fs::path file = cardDirectoryOf(machine) / toPath(fileName);
  std::error_code error;
  if (!fs::is_regular_file(file, error)) throw shared::CoreError(api::ERROR_CARD_FILE_MISSING, trf("这个机型的卡目录里没有 {fileName}", {{"fileName", fileName}}));
  return readRomFile(file);
}

void DiskRomStorage::storeCard(const std::string& machine, const std::string& fileName, const std::vector<std::uint8_t>& bytes) {
  requirePlainName(fileName);
  writeRomFile(cardDirectoryOf(machine), cardDirectoryOf(machine) / toPath(fileName), bytes);
}

void DiskRomStorage::select(const std::string& machine, const std::string& fileName) {
  std::error_code error;
  if (!fs::is_regular_file(fileOf(machine, fileName), error)) throw shared::CoreError(api::ERROR_ROM_FILE_NOT_FOUND, trf("这个机型的 ROM 目录里没有 {fileName}", {{"fileName", fileName}}));
  auto selection = readSelection();
  selection[machine] = fileName;
  writeSelection(selection);
}

void DiskRomStorage::clearSelection(const std::string& machine) {
  requirePlainName(machine);
  auto selection = readSelection();
  if (selection.erase(machine) != 0) writeSelection(selection);
}

void DiskRomStorage::remove(const std::string& machine, const std::string& fileName) {
  const fs::path file = fileOf(machine, fileName);
  std::error_code error;
  fs::remove(file, error);
  if (error) accessFailed(tr("无法删除 ROM 文件"), file);
  auto selection = readSelection();
  const auto chosen = selection.find(machine);
  if (chosen != selection.end() && chosen->second == fileName) {
    selection.erase(chosen);
    writeSelection(selection);
  }
}

}  // namespace ember::infra::machines
