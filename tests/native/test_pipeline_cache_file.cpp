// Synthetic standalone test; no game, GPU or Vulkan SDK.
// Checks the persistent VkPipelineCache file format: wrapper header packing,
// the file name, binding to vendorID / deviceID / driverVersion /
// pipelineCacheUUID, and rejection of missing, empty, truncated, corrupt and
// oversized files, plus the atomic file replacement.
#include <rex/graphics/vulkan/pipeline_cache_store.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <random>
#include <span>
#include <string>
#include <system_error>
#include <vector>

namespace pcs = rex::graphics::vulkan::pipeline_cache_store;
namespace fs = std::filesystem;

namespace {

int failures = 0;

#define CHECK(condition)                                                              \
  do {                                                                                \
    if (!(condition)) {                                                               \
      std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #condition "\n"; \
      ++failures;                                                                     \
    }                                                                                 \
  } while (0)

#define CHECK_STATUS(actual, expected)                                                    \
  do {                                                                                    \
    const pcs::Status actual_status = (actual);                                           \
    if (actual_status != (expected)) {                                                    \
      std::cerr << __FILE__ << ":" << __LINE__ << ": " #actual " was \""                  \
                << pcs::Describe(actual_status) << "\", expected \""                      \
                << pcs::Describe(expected) << "\"\n";                                     \
      ++failures;                                                                         \
    }                                                                                     \
  } while (0)

pcs::DeviceKey MakeKey() {
  pcs::DeviceKey key;
  key.vendor_id = 0x5143;  // Qualcomm's PCI vendor ID.
  key.device_id = 0x43050A01;
  key.driver_version = 0x80000000u | 0x2EC;
  for (size_t i = 0; i < pcs::kUuidSize; ++i) {
    key.pipeline_cache_uuid[i] = uint8_t(0xA0 + i);
  }
  return key;
}

void PutU32(std::vector<uint8_t>& bytes, size_t offset, uint32_t value) {
  for (size_t i = 0; i < 4; ++i) {
    bytes[offset + i] = uint8_t(value >> (8 * i));
  }
}

void PutU64(std::vector<uint8_t>& bytes, size_t offset, uint64_t value) {
  for (size_t i = 0; i < 8; ++i) {
    bytes[offset + i] = uint8_t(value >> (8 * i));
  }
}

uint32_t GetU32(const std::vector<uint8_t>& bytes, size_t offset) {
  uint32_t value = 0;
  for (size_t i = 0; i < 4; ++i) {
    value |= uint32_t(bytes[offset + i]) << (8 * i);
  }
  return value;
}

uint64_t GetU64(const std::vector<uint8_t>& bytes, size_t offset) {
  uint64_t value = 0;
  for (size_t i = 0; i < 8; ++i) {
    value |= uint64_t(bytes[offset + i]) << (8 * i);
  }
  return value;
}

// What vkGetPipelineCacheData returns: VkPipelineCacheHeaderVersionOne, then
// driver-specific bytes.
std::vector<uint8_t> MakeVulkanData(const pcs::DeviceKey& key, size_t payload_size) {
  std::vector<uint8_t> data(pcs::kVulkanHeaderSize + payload_size);
  PutU32(data, 0, uint32_t(pcs::kVulkanHeaderSize));
  PutU32(data, 4, pcs::kVulkanHeaderVersionOne);
  PutU32(data, 8, key.vendor_id);
  PutU32(data, 12, key.device_id);
  for (size_t i = 0; i < pcs::kUuidSize; ++i) {
    data[16 + i] = key.pipeline_cache_uuid[i];
  }
  for (size_t i = 0; i < payload_size; ++i) {
    data[pcs::kVulkanHeaderSize + i] = uint8_t(i * 37 + 11);
  }
  return data;
}

pcs::Status UnpackStatus(const std::vector<uint8_t>& file, const pcs::DeviceKey& key) {
  return pcs::Unpack(file, key, nullptr);
}

void WriteBytes(const fs::path& path, const std::vector<uint8_t>& bytes) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
}

std::vector<uint8_t> ReadBytes(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void TestFileName() {
  const pcs::DeviceKey key = MakeKey();
  CHECK(pcs::FileName(key) ==
        "vk_pipeline_cache_00005143_43050a01_800002ec_a0a1a2a3a4a5a6a7a8a9aaabacadaeaf.bin");
  CHECK(pcs::FileName(pcs::DeviceKey{}) ==
        "vk_pipeline_cache_00000000_00000000_00000000_00000000000000000000000000000000.bin");

  // Every key field changes the name.
  pcs::DeviceKey other = key;
  other.vendor_id ^= 1;
  CHECK(pcs::FileName(other) != pcs::FileName(key));
  other = key;
  other.device_id ^= 1;
  CHECK(pcs::FileName(other) != pcs::FileName(key));
  other = key;
  other.driver_version ^= 1;
  CHECK(pcs::FileName(other) != pcs::FileName(key));
  other = key;
  other.pipeline_cache_uuid[15] ^= 1;
  CHECK(pcs::FileName(other) != pcs::FileName(key));

  // Only a plain file name: no directory separators or drive letters.
  const std::string name = pcs::FileName(key);
  CHECK(name.find('/') == std::string::npos);
  CHECK(name.find('\\') == std::string::npos);
  CHECK(name.find(':') == std::string::npos);
  CHECK(fs::path(name).filename().string() == name);
}

void TestChecksum() {
  // FNV-1a 64 reference values.
  CHECK(pcs::Checksum({}) == 0xCBF29CE484222325ull);
  const uint8_t a[] = {'a'};
  CHECK(pcs::Checksum(a) == 0xAF63DC4C8601EC8Cull);
  const uint8_t foobar[] = {'f', 'o', 'o', 'b', 'a', 'r'};
  CHECK(pcs::Checksum(foobar) == 0x85944171F73967E8ull);
}

void TestPackLayout() {
  const pcs::DeviceKey key = MakeKey();
  const std::vector<uint8_t> data = MakeVulkanData(key, 100);
  const std::vector<uint8_t> file = pcs::Pack(key, data);
  CHECK(file.size() == pcs::kHeaderSize + data.size());
  if (file.size() != pcs::kHeaderSize + data.size()) {
    return;
  }
  CHECK(file[0] == 'R' && file[1] == 'X' && file[2] == 'P' && file[3] == 'C');
  CHECK(GetU32(file, 0) == pcs::kMagic);
  CHECK(GetU32(file, 4) == pcs::kFormatVersion);
  CHECK(GetU32(file, 8) == pcs::kHeaderSize);
  CHECK(GetU32(file, 12) == key.vendor_id);
  CHECK(GetU32(file, 16) == key.device_id);
  CHECK(GetU32(file, 20) == key.driver_version);
  for (size_t i = 0; i < pcs::kUuidSize; ++i) {
    CHECK(file[24 + i] == key.pipeline_cache_uuid[i]);
  }
  CHECK(GetU64(file, 40) == data.size());
  CHECK(GetU64(file, 48) == pcs::Checksum(data));
  CHECK(GetU64(file, 56) == 0);
  CHECK(std::equal(data.begin(), data.end(), file.begin() + pcs::kHeaderSize));

  std::span<const uint8_t> unpacked;
  CHECK_STATUS(pcs::Unpack(file, key, &unpacked), pcs::Status::kOk);
  CHECK(unpacked.size() == data.size() &&
        std::equal(unpacked.begin(), unpacked.end(), data.begin()));

  // A cache with no pipelines yet is just Vulkan's header, and is valid.
  const std::vector<uint8_t> header_only = MakeVulkanData(key, 0);
  CHECK_STATUS(UnpackStatus(pcs::Pack(key, header_only), key), pcs::Status::kOk);
}

void TestKeyMismatch() {
  const pcs::DeviceKey key = MakeKey();
  const std::vector<uint8_t> file = pcs::Pack(key, MakeVulkanData(key, 64));

  pcs::DeviceKey other = key;
  other.vendor_id = 0x13B5;  // ARM.
  CHECK_STATUS(UnpackStatus(file, other), pcs::Status::kVendorMismatch);
  other = key;
  other.device_id = 0x44050A01;
  CHECK_STATUS(UnpackStatus(file, other), pcs::Status::kDeviceMismatch);
  other = key;
  other.driver_version = key.driver_version + 1;
  CHECK_STATUS(UnpackStatus(file, other), pcs::Status::kDriverVersionMismatch);
  for (size_t i = 0; i < pcs::kUuidSize; ++i) {
    other = key;
    other.pipeline_cache_uuid[i] ^= 0x01;
    CHECK_STATUS(UnpackStatus(file, other), pcs::Status::kUuidMismatch);
  }

  // The wrapper matches but the Vulkan header inside names another device: the
  // driver would reject it, and so must the loader.
  const auto inner_mismatch = [&](const pcs::DeviceKey& inner_key) {
    std::vector<uint8_t> forged = pcs::Pack(inner_key, MakeVulkanData(inner_key, 64));
    PutU32(forged, 12, key.vendor_id);
    PutU32(forged, 16, key.device_id);
    PutU32(forged, 20, key.driver_version);
    for (size_t i = 0; i < pcs::kUuidSize; ++i) {
      forged[24 + i] = key.pipeline_cache_uuid[i];
    }
    return UnpackStatus(forged, key);
  };
  other = key;
  other.vendor_id ^= 0x100;
  CHECK_STATUS(inner_mismatch(other), pcs::Status::kVendorMismatch);
  other = key;
  other.device_id ^= 0x100;
  CHECK_STATUS(inner_mismatch(other), pcs::Status::kDeviceMismatch);
  other = key;
  other.pipeline_cache_uuid[7] ^= 0x80;
  CHECK_STATUS(inner_mismatch(other), pcs::Status::kUuidMismatch);

  // Pack refuses data from another device.
  other = key;
  other.device_id ^= 0x100;
  CHECK(pcs::Pack(key, MakeVulkanData(other, 64)).empty());
  CHECK_STATUS(pcs::ValidateVulkanData(MakeVulkanData(other, 64), key),
               pcs::Status::kDeviceMismatch);
  CHECK_STATUS(pcs::ValidateVulkanData(MakeVulkanData(key, 64), key), pcs::Status::kOk);
}

void TestBadVulkanHeader() {
  const pcs::DeviceKey key = MakeKey();
  // Shorter than VkPipelineCacheHeaderVersionOne.
  std::vector<uint8_t> data = MakeVulkanData(key, 0);
  data.resize(pcs::kVulkanHeaderSize - 1);
  CHECK_STATUS(pcs::ValidateVulkanData(data, key), pcs::Status::kBadVulkanHeader);
  CHECK(pcs::Pack(key, data).empty());
  CHECK(pcs::Pack(key, {}).empty());

  // headerSize too small, or larger than the data.
  data = MakeVulkanData(key, 16);
  PutU32(data, 0, 16);
  CHECK_STATUS(pcs::ValidateVulkanData(data, key), pcs::Status::kBadVulkanHeader);
  PutU32(data, 0, uint32_t(data.size() + 1));
  CHECK_STATUS(pcs::ValidateVulkanData(data, key), pcs::Status::kBadVulkanHeader);
  // A larger headerSize that fits is allowed by the spec.
  PutU32(data, 0, uint32_t(data.size()));
  CHECK_STATUS(pcs::ValidateVulkanData(data, key), pcs::Status::kOk);

  // Unknown header version.
  data = MakeVulkanData(key, 16);
  PutU32(data, 4, 2);
  CHECK_STATUS(pcs::ValidateVulkanData(data, key), pcs::Status::kBadVulkanHeader);

  // The same check runs inside Unpack: forge a wrapper around a bad blob.
  std::vector<uint8_t> file = pcs::Pack(key, MakeVulkanData(key, 16));
  file[pcs::kHeaderSize + 4] = 7;  // headerVersion.
  PutU64(file, 48, pcs::Checksum(std::span<const uint8_t>(file).subspan(pcs::kHeaderSize)));
  CHECK_STATUS(UnpackStatus(file, key), pcs::Status::kBadVulkanHeader);
}

void TestCorruptWrapper() {
  const pcs::DeviceKey key = MakeKey();
  const std::vector<uint8_t> good = pcs::Pack(key, MakeVulkanData(key, 200));

  CHECK_STATUS(UnpackStatus({}, key), pcs::Status::kEmpty);

  // Truncated anywhere inside the wrapper header.
  for (size_t size : {size_t(1), size_t(4), size_t(39), pcs::kHeaderSize - 1}) {
    std::vector<uint8_t> file(good.begin(), good.begin() + size);
    CHECK_STATUS(UnpackStatus(file, key), pcs::Status::kTruncated);
  }
  // Truncated inside the data, including right after the header.
  for (size_t size : {pcs::kHeaderSize, pcs::kHeaderSize + 10, good.size() - 1}) {
    std::vector<uint8_t> file(good.begin(), good.begin() + size);
    CHECK_STATUS(UnpackStatus(file, key), pcs::Status::kSizeMismatch);
  }
  // Trailing bytes.
  std::vector<uint8_t> file = good;
  file.push_back(0);
  CHECK_STATUS(UnpackStatus(file, key), pcs::Status::kSizeMismatch);

  // Size field disagreeing with the data, both ways, and absurdly large.
  for (uint64_t size : {uint64_t(good.size() - pcs::kHeaderSize - 1),
                        uint64_t(good.size() - pcs::kHeaderSize + 1), uint64_t(0),
                        ~uint64_t(0)}) {
    file = good;
    PutU64(file, 40, size);
    CHECK_STATUS(UnpackStatus(file, key), pcs::Status::kSizeMismatch);
  }

  file = good;
  file[0] ^= 0xFF;
  CHECK_STATUS(UnpackStatus(file, key), pcs::Status::kBadMagic);
  file = good;
  PutU32(file, 4, pcs::kFormatVersion + 1);
  CHECK_STATUS(UnpackStatus(file, key), pcs::Status::kBadVersion);
  file = good;
  PutU32(file, 4, 0);
  CHECK_STATUS(UnpackStatus(file, key), pcs::Status::kBadVersion);
  file = good;
  PutU32(file, 8, pcs::kHeaderSize + 8);
  CHECK_STATUS(UnpackStatus(file, key), pcs::Status::kBadHeaderSize);

  // A flipped bit anywhere in the data.
  for (size_t offset : {pcs::kHeaderSize + pcs::kVulkanHeaderSize, good.size() - 1}) {
    file = good;
    file[offset] ^= 0x10;
    CHECK_STATUS(UnpackStatus(file, key), pcs::Status::kChecksumMismatch);
  }
  file = good;
  PutU64(file, 48, GetU64(good, 48) ^ 1);
  CHECK_STATUS(UnpackStatus(file, key), pcs::Status::kChecksumMismatch);

  // A wrong magic is reported before anything else, so the description in the
  // log is about the real problem.
  file = std::vector<uint8_t>(pcs::kHeaderSize, 0);
  CHECK_STATUS(UnpackStatus(file, key), pcs::Status::kBadMagic);

  // Every status has a description.
  for (int s = int(pcs::Status::kOk); s <= int(pcs::Status::kBadVulkanHeader); ++s) {
    CHECK(!pcs::Describe(pcs::Status(s)).empty());
  }
}

void TestTooLarge() {
  const pcs::DeviceKey key = MakeKey();
  // Data that would make the file exactly the limit is accepted; one byte more is not.
  const size_t max_payload = size_t(pcs::kMaxFileSize) - pcs::kHeaderSize - pcs::kVulkanHeaderSize;
  std::vector<uint8_t> data = MakeVulkanData(key, max_payload);
  CHECK(pcs::Pack(key, data).size() == pcs::kMaxFileSize);
  data.push_back(0);
  CHECK(pcs::Pack(key, data).empty());

  // Unpack rejects an oversized buffer before looking at its header.
  std::vector<uint8_t> file = pcs::Pack(key, MakeVulkanData(key, 16));
  file.resize(size_t(pcs::kMaxFileSize) + 1);
  CHECK_STATUS(UnpackStatus(file, key), pcs::Status::kTooLarge);
}

void TestLoadAndSave(const fs::path& dir) {
  const pcs::DeviceKey key = MakeKey();
  const fs::path path = dir / pcs::FileName(key);
  std::vector<uint8_t> loaded = {1, 2, 3};

  // Missing file.
  CHECK_STATUS(pcs::Load(path, key, loaded), pcs::Status::kMissing);
  CHECK(loaded.empty());

  // Empty file.
  WriteBytes(path, {});
  loaded = {1};
  CHECK_STATUS(pcs::Load(path, key, loaded), pcs::Status::kEmpty);
  CHECK(loaded.empty());

  // Round trip.
  const std::vector<uint8_t> data = MakeVulkanData(key, 4096);
  CHECK(pcs::Save(path, key, data));
  CHECK_STATUS(pcs::Load(path, key, loaded), pcs::Status::kOk);
  CHECK(loaded == data);
  CHECK(!fs::exists(fs::path(path.string() + ".tmp")));

  // A key mismatch on disk is reported and the data isn't returned.
  pcs::DeviceKey newer_driver = key;
  ++newer_driver.driver_version;
  loaded = {1};
  CHECK_STATUS(pcs::Load(path, newer_driver, loaded), pcs::Status::kDriverVersionMismatch);
  CHECK(loaded.empty());

  // Truncated on disk.
  std::vector<uint8_t> bytes = ReadBytes(path);
  bytes.resize(bytes.size() / 2);
  WriteBytes(path, bytes);
  CHECK_STATUS(pcs::Load(path, key, loaded), pcs::Status::kSizeMismatch);
  CHECK(loaded.empty());
  bytes.resize(10);
  WriteBytes(path, bytes);
  CHECK_STATUS(pcs::Load(path, key, loaded), pcs::Status::kTruncated);

  // Saving replaces a bad file.
  const std::vector<uint8_t> data2 = MakeVulkanData(key, 77);
  CHECK(pcs::Save(path, key, data2));
  CHECK_STATUS(pcs::Load(path, key, loaded), pcs::Status::kOk);
  CHECK(loaded == data2);

  // A file over 64 MB is rejected without being read. resize_file makes it
  // quickly, sparse where the file system allows.
  const fs::path big = dir / "big.bin";
  CHECK(pcs::Save(big, key, data));
  std::error_code ec;
  fs::resize_file(big, pcs::kMaxFileSize + 1, ec);
  CHECK(!ec);
  loaded = {1};
  CHECK_STATUS(pcs::Load(big, key, loaded), pcs::Status::kTooLarge);
  CHECK(loaded.empty());
  fs::remove(big, ec);

  // Saving data that isn't valid writes nothing and keeps the old file.
  const std::vector<uint8_t> before = ReadBytes(path);
  pcs::DeviceKey other = key;
  other.vendor_id ^= 1;
  CHECK(!pcs::Save(path, key, MakeVulkanData(other, 8)));
  CHECK(ReadBytes(path) == before);
  CHECK(!fs::exists(fs::path(path.string() + ".tmp")));

  // A missing directory fails cleanly.
  CHECK(!pcs::Save(dir / "missing" / "file.bin", key, data));
  CHECK(!fs::exists(dir / "missing"));

  // A stale .tmp from an earlier crash doesn't get in the way.
  WriteBytes(fs::path(path.string() + ".tmp"), {9, 9, 9});
  CHECK(pcs::Save(path, key, data));
  CHECK_STATUS(pcs::Load(path, key, loaded), pcs::Status::kOk);
  CHECK(loaded == data);
  CHECK(!fs::exists(fs::path(path.string() + ".tmp")));
}

}  // namespace

int main() {
  const fs::path dir = fs::temp_directory_path() /
                       ("rex_pipeline_cache_file_test_" + std::to_string(std::random_device{}()));
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir);

  TestFileName();
  TestChecksum();
  TestPackLayout();
  TestKeyMismatch();
  TestBadVulkanHeader();
  TestCorruptWrapper();
  TestTooLarge();
  TestLoadAndSave(dir);

  fs::remove_all(dir, ec);
  if (failures) {
    std::cerr << "FAIL: " << failures << " pipeline cache file check(s) failed\n";
    return 1;
  }
  std::cout << "PASS: header packing, file name, key binding, corrupt and oversized file "
               "rejection, and atomic replace\n";
  return 0;
}
