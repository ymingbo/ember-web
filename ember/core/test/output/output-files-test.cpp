/*
 * ------------------------------------------------------------------------
 * 名称：output-files-test.cpp
 * 说明：输出服务的文件写入测试：调试文本文件写入（先临时后改名、文件名校验）、
 *       截图文件名规则、截图服务未绑定运行服务与非法参数、系统服务的版本。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-30
 * 备注：文件写到临时目录里的唯一子目录，用完删除。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "infra/output/debug-text-file-writer.hpp"
#include "infra/output/png-screenshot-service.hpp"
#include "logic/system/local-system-service.hpp"
#include "shared/errors/core-error.hpp"

namespace {

namespace fs = std::filesystem;
using ember::infra::output::DebugTextFileWriter;
using ember::infra::output::isValidScreenshotFileName;
using ember::infra::output::PngScreenshotService;
using ember::logic::system::LocalSystemService;

/** 唯一的临时目录，用完删除。 */
struct TempDir {
  fs::path path;
  TempDir() {
    path = fs::temp_directory_path() / ("ember-output-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(path);
  }
  ~TempDir() {
    std::error_code error;
    fs::remove_all(path, error);
  }
};

TEST(DebugTextFileWriter, WritesLinesAtomicallyAndRejectsBadNames) {
  TempDir dir;
  DebugTextFileWriter writer([&dir] { return dir.path; });
  const std::string path = writer.writeLines("trace.log", {"第一行", "第二行"});
  {
    std::ifstream in(path);
    std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_EQ(content, "第一行\n第二行\n");
  }
  EXPECT_FALSE(fs::exists(dir.path / "trace.log.tmp")) << "临时文件改名后不留下";
  // 覆盖写入（先关掉读流，Windows 上改名不能盖着打开的文件）
  writer.writeLines("trace.log", {"新"});
  {
    std::ifstream again(path);
    std::string updated((std::istreambuf_iterator<char>(again)), std::istreambuf_iterator<char>());
    EXPECT_EQ(updated, "新\n");
  }
  EXPECT_THROW(writer.validateName("../evil"), ember::shared::CoreError);
  EXPECT_THROW(writer.validateName("a/b"), ember::shared::CoreError);
  EXPECT_THROW(writer.writeLines(".hidden", {"x"}), ember::shared::CoreError);
}

TEST(DebugTextFileWriter, WritesRawBytes) {
  TempDir dir;
  DebugTextFileWriter writer([&dir] { return dir.path; });
  const std::vector<std::uint8_t> bytes{0x00, 0xFF, 0x5A};
  const std::string path = writer.writeBytes("data.bin", bytes);
  std::ifstream in(path, std::ios::binary);
  std::vector<std::uint8_t> read((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  EXPECT_EQ(read, bytes);
}

TEST(ScreenshotFileName, AcceptsPlainNamesAndRejectsPathsAndReservedNames) {
  EXPECT_TRUE(isValidScreenshotFileName("shot.png"));
  EXPECT_TRUE(isValidScreenshotFileName("my shot-1.png"));
  EXPECT_FALSE(isValidScreenshotFileName(""));
  EXPECT_FALSE(isValidScreenshotFileName(".hidden"));
  EXPECT_FALSE(isValidScreenshotFileName("trail."));
  EXPECT_FALSE(isValidScreenshotFileName("a/b.png"));
  EXPECT_FALSE(isValidScreenshotFileName("a\\b.png"));
  EXPECT_FALSE(isValidScreenshotFileName("a..b"));
  EXPECT_FALSE(isValidScreenshotFileName("CON"));
  EXPECT_FALSE(isValidScreenshotFileName("con.png"));
  EXPECT_FALSE(isValidScreenshotFileName(std::string(101, 'a')));
}

TEST(PngScreenshotService, RejectsBadFormatAndNameAndNeedsAPicture) {
  TempDir dir;
  PngScreenshotService service([&dir] { return dir.path; });
  EXPECT_THROW(service.capture("bmp", std::nullopt), ember::shared::SchemaError);
  EXPECT_THROW(service.capture("png", std::string("../evil")), ember::shared::CoreError);
  // 没绑定运行服务：没有画面
  EXPECT_THROW(service.capture("png", std::nullopt), ember::shared::CoreError);
}

TEST(LocalSystemService, ReturnsTheGivenVersions) {
  LocalSystemService service("1.2.3", "4.5.6");
  const auto version = service.version();
  EXPECT_EQ(version.appVersion, "1.2.3");
  EXPECT_EQ(version.coreVersion, "4.5.6");
}

}  // namespace