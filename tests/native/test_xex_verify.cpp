#include "../../src/core/xex_verify.h"
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <vector>

static void Require(bool ok, const char* message) {
  if (!ok) throw std::runtime_error(message);
}

static uint64_t FileMtimeNs(const std::filesystem::path& path) {
  const auto last_write = std::filesystem::last_write_time(path);
  return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                      last_write.time_since_epoch())
                      .count());
}

static void RunCacheRegressionTests(const std::filesystem::path& root) {
  using namespace fable2::xexverify;

  std::string enabled_hash;
  std::string disabled_hash;
  for (const auto& version : fable2::versions::kVersions) {
    if (IsEnabledVersion(version) && enabled_hash.empty()) {
      enabled_hash = std::string(version.hash);
    } else if (!IsEnabledVersion(version) && disabled_hash.empty()) {
      disabled_hash = std::string(version.hash);
    }
  }
  Require(!enabled_hash.empty(), "no enabled version found for active profile");
  Require(!disabled_hash.empty(), "no disabled version found for active profile");

  const auto cache_dir = root / "cache-regression";
  std::filesystem::create_directory(cache_dir);
  const auto cached_xex = cache_dir / "default.xex";
  const auto marker = cache_dir / "default.xex.sha256";
  {
    std::ofstream out(cached_xex, std::ios::binary);
    out << "synthetic-xex-payload";
  }

  const auto orig_write_time = std::filesystem::last_write_time(cached_xex);
  const uint64_t orig_size = uint64_t(std::filesystem::file_size(cached_xex));
  const uint64_t orig_mtime = FileMtimeNs(cached_xex);
  const std::string orig_source_path =
      std::filesystem::weakly_canonical(cached_xex).string();

  // 1. Cache hit: valid marker returns VerifiedCached without re-hashing
  //    (re-hashing this synthetic payload would return Mismatch).
  WriteMarker(marker,
              Marker{true, enabled_hash, orig_size, orig_mtime, orig_source_path});
  const auto hit = Check(cached_xex, marker);
  Require(hit.result == Result::VerifiedCached && hit.actual_hash == enabled_hash,
          "valid marker did not return VerifiedCached without re-hashing");

  // 2. Size change invalidation: changing size while preserving mtime forces re-hash.
  {
    std::ofstream out(cached_xex, std::ios::binary | std::ios::app);
    out << "!";
  }
  std::filesystem::last_write_time(cached_xex, orig_write_time);
  Require(uint64_t(std::filesystem::file_size(cached_xex)) == orig_size + 1,
          "failed to change synthetic file size");
  Require(FileMtimeNs(cached_xex) == orig_mtime,
          "failed to preserve synthetic file mtime");
  Require(Check(cached_xex, marker).result == Result::Mismatch,
          "size change did not invalidate verification cache");

  // Restore original content and mtime for subsequent checks.
  {
    std::ofstream out(cached_xex, std::ios::binary | std::ios::trunc);
    out << "synthetic-xex-payload";
  }
  std::filesystem::last_write_time(cached_xex, orig_write_time);
  Require(Check(cached_xex, marker).result == Result::VerifiedCached,
          "restored file did not hit verification cache");

  // 3. Mtime change invalidation: changing mtime while preserving size forces re-hash.
  std::filesystem::last_write_time(cached_xex,
                                   orig_write_time + std::chrono::seconds(5));
  Require(Check(cached_xex, marker).result == Result::Mismatch,
          "mtime change did not invalidate verification cache");
  std::filesystem::last_write_time(cached_xex, orig_write_time);

  // 4. source_path mismatch invalidation: identical file at another path forces re-hash.
  const auto other_xex = cache_dir / "other.xex";
  {
    std::ofstream out(other_xex, std::ios::binary);
    out << "synthetic-xex-payload";
  }
  std::filesystem::last_write_time(other_xex, orig_write_time);
  Require(Check(other_xex, marker).result == Result::Mismatch,
          "source_path mismatch did not invalidate verification cache");

  // 5. Unaccepted profile hash rejection: marker with disabled hash is rejected.
  WriteMarker(marker,
              Marker{true, disabled_hash, orig_size, orig_mtime, orig_source_path});
  Require(Check(cached_xex, marker).result == Result::Mismatch,
          "unaccepted profile hash in marker was not rejected");
}

static void RunStartupBenchmark(const std::filesystem::path& root) {
  using namespace fable2::xexverify;
  constexpr size_t kDefaultXexSize = 21'217'280;  // 21.2 MB GOTY default.xex

  std::string enabled_hash;
  for (const auto& version : fable2::versions::kVersions) {
    if (IsEnabledVersion(version)) {
      enabled_hash = std::string(version.hash);
      break;
    }
  }
  Require(!enabled_hash.empty(), "no enabled version found for benchmark");

  const auto bench_dir = root / "bench";
  std::filesystem::create_directory(bench_dir);
  const auto bench_xex = bench_dir / "default.xex";
  const auto cold_marker = bench_dir / "cold.sha256";
  const auto warm_marker = bench_dir / "warm.sha256";

  {
    std::ofstream out(bench_xex, std::ios::binary);
    std::vector<char> chunk(65536, 0x5a);
    size_t remaining = kDefaultXexSize;
    while (remaining > 0) {
      const size_t n = remaining < chunk.size() ? remaining : chunk.size();
      out.write(chunk.data(), std::streamsize(n));
      remaining -= n;
    }
  }
  Require(uint64_t(std::filesystem::file_size(bench_xex)) == kDefaultXexSize,
          "benchmark file size mismatch");

  const std::string source_path =
      std::filesystem::weakly_canonical(bench_xex).string();
  WriteMarker(warm_marker, Marker{true, enabled_hash, kDefaultXexSize,
                                  FileMtimeNs(bench_xex), source_path});

  auto elapsed_ms = [](auto fn) {
    const auto t0 = std::chrono::steady_clock::now();
    fn();
    const auto t1 = std::chrono::steady_clock::now();
    return std::chrono::duration<double, std::milli>(t1 - t0).count();
  };

  // Baseline cold: OnPostInitLogging Sha256File + OnLoadXexImage cold Check.
  const double baseline_cold_ms = elapsed_ms([&] {
    std::string h1, h2;
    Require(Sha256File(bench_xex, h1), "baseline cold pass 1 failed");
    Require(Sha256File(bench_xex, h2), "baseline cold pass 2 failed");
    Require(h1 == h2, "baseline cold hashes differed");
  });

  // Baseline warm: OnPostInitLogging Sha256File + OnLoadXexImage cached Check.
  const double baseline_warm_ms = elapsed_ms([&] {
    std::string h;
    Require(Sha256File(bench_xex, h), "baseline warm Sha256File failed");
    const auto o = Check(bench_xex, warm_marker);
    Require(o.result == Result::VerifiedCached, "baseline warm Check missed cache");
  });

  // Post-fix cold: single Check pass in OnPostInitLogging, reused in OnLoadXexImage.
  const double postfix_cold_ms = elapsed_ms([&] {
    const auto o = Check(bench_xex, cold_marker);
    Require(o.result == Result::Mismatch, "post-fix cold Check unexpected result");
  });

  // Post-fix warm: single cached Check pass in OnPostInitLogging, reused in OnLoadXexImage.
  const double postfix_warm_ms = elapsed_ms([&] {
    const auto o = Check(bench_xex, warm_marker);
    Require(o.result == Result::VerifiedCached, "post-fix warm Check missed cache");
  });

  std::cout << std::fixed << std::setprecision(3)
            << "Startup verification benchmark (" << kDefaultXexSize
            << " bytes, profile=" << kBuildProfile << "):\n"
            << "  baseline cold (2x Sha256File):       " << baseline_cold_ms << " ms\n"
            << "  post-fix cold (1x Check):            " << postfix_cold_ms << " ms\n"
            << "  baseline warm (Sha256File + cached): " << baseline_warm_ms << " ms\n"
            << "  post-fix warm (1x cached Check):     " << postfix_warm_ms << " ms\n";
}

int main(int argc, char** argv) {
  using namespace fable2::xexverify;
  try {
    const auto root = std::filesystem::temp_directory_path() /
        ("fable2-xex-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Require(std::filesystem::create_directory(root), "fixture directory already exists");
    struct Cleanup {
      std::filesystem::path path;
      ~Cleanup() {
        // Only this newly-created, uniquely named synthetic fixture directory.
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
      }
    } cleanup{root};
    const auto fixture = root / "synthetic.xex";
    { std::ofstream out(fixture, std::ios::binary); out << "abc"; }
    std::string digest;
    Require(Sha256File(fixture, digest) && digest == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "SHA-256 abc vector");
    Require(Check(root / "missing", root / "marker").result == Result::ReadFailed, "missing file accepted");
    Require(Check(fixture, root / "marker").result == Result::Mismatch, "unknown fixture accepted");
    Require(!IsAcceptedHash("unknown") && DefaultLanguage("unknown") == 0, "unknown version accepted");
    for (const auto& version : fable2::versions::kVersions) {
      Require(IsAcceptedHash(version.hash) == IsEnabledVersion(version), "catalogue acceptance differs");
      Require(DefaultLanguage(version.hash) == version.language, "catalogue language differs");
      if (!IsEnabledVersion(version)) {
        Require(!HasCompatibleContent(root, version.hash), "disabled/unsupported profile accepted");
        continue;
      }
      const auto content = root / version.id;
      std::filesystem::create_directory(content);
      for (auto marker : version.required_files) {
        std::filesystem::create_directories((content / marker).parent_path());
        std::ofstream(content / marker) << "synthetic";
      }
      Require(HasCompatibleContent(content, version.hash), "catalogue markers rejected");
      for (auto marker : version.required_files) {
        std::filesystem::remove(content / marker);
        Require(!HasCompatibleContent(content, version.hash), "missing required marker accepted");
        std::ofstream(content / marker) << "synthetic";
      }
      for (auto marker : version.reject_files) {
        std::filesystem::create_directories((content / marker).parent_path());
        std::ofstream(content / marker) << "synthetic";
      }
      for (auto marker : version.reject_directories)
        std::filesystem::create_directories(content / marker);
      if (!version.reject_files.empty() || !version.reject_directories.empty()) {
        Require(!HasCompatibleContent(content, version.hash), "mixed content accepted");
        for (auto marker : version.reject_files) {
          std::filesystem::remove(content / marker);
          Require(HasCompatibleContent(content, version.hash), "partial rejection rule rejected a matching dump");
          std::ofstream(content / marker) << "synthetic";
        }
      }
    }
    RunCacheRegressionTests(root);
    bool run_bench = false;
    for (int i = 1; i < argc; ++i) {
      if (std::string_view(argv[i]) == "--bench") {
        run_bench = true;
        continue;
      }
      auto first = Check(argv[i], root / "marker");
      Require(first.result == Result::VerifiedFresh, "original profile hash failed or cross-root cache reused");
      Require(Check(argv[i], root / "marker").result == Result::VerifiedCached, "same-root cache failed");
      std::cout << "Verified original profile " << first.actual_hash << '\n';
    }
    if (run_bench) {
      RunStartupBenchmark(root);
    }
    std::cout << "Catalogue-driven hash/language/content and cache tests passed: " << kBuildProfile << '\n';
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
