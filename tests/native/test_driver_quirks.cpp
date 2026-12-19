// Copyright 2026 Fable II Recomp contributors.
// Released under the BSD license; see LICENSE in the root for more details.
//
// Standalone unit test for the Vulkan driver quirk registry (T-053).
// Compiles without Vulkan headers, SDL, or a GPU.

#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

#include <rex/ui/vulkan/driver_quirks.h>

namespace {

namespace dq = rex::ui::vulkan::driver_quirks;

void Check(bool cond, const char* msg) {
  if (!cond) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    std::exit(1);
  }
}

constexpr dq::Quirk kTestQuirkQualcommSystem = static_cast<dq::Quirk>(0);
constexpr dq::Quirk kTestQuirkTurnipRange = static_cast<dq::Quirk>(1);
constexpr dq::Quirk kTestQuirkVendorWide = static_cast<dq::Quirk>(2);

constexpr dq::QuirkDescriptor kSyntheticDescriptors[] = {
    {kTestQuirkQualcommSystem, "qualcomm_system_example"},
    {kTestQuirkTurnipRange, "turnip_version_range_example"},
    {kTestQuirkVendorWide, "vendor_wide_example"},
};

constexpr dq::QuirkRule kSyntheticRules[] = {
    {
        .quirk = kTestQuirkQualcommSystem,
        .driver_id = dq::kDriverIdQualcommProprietary,
        .vendor_id = dq::kVendorIdQualcomm,
        .min_device_id = 0x43050000u,
        .max_device_id = 0x4405FFFFu,
        .min_driver_version = 512u << 22,
        .max_driver_version = (512u << 22) | 800u,
        .symptom = "synthetic Qualcomm proprietary driver symptom",
        .investigation_doc = "docs/investigations/synthetic-qualcomm.md",
        .date = "2026-12-19",
    },
    {
        .quirk = kTestQuirkTurnipRange,
        .driver_id = dq::kDriverIdMesaTurnip,
        .vendor_id = dq::kVendorIdQualcomm,
        .min_device_id = 0u,
        .max_device_id = UINT32_MAX,
        .min_driver_version = 0x06400000u,
        .max_driver_version = 0x06800000u,
        .symptom = "synthetic Mesa Turnip version range symptom",
        .investigation_doc = "docs/investigations/synthetic-turnip.md",
        .date = "2026-12-19",
    },
    {
        .quirk = kTestQuirkVendorWide,
        .driver_id = dq::kDriverIdAny,
        .vendor_id = 0x13B5u,  // ARM Mali
        .min_device_id = 0u,
        .max_device_id = UINT32_MAX,
        .min_driver_version = 100u,
        .max_driver_version = 200u,
        .symptom = "synthetic wildcard driver_id vendor rule",
        .investigation_doc = "docs/investigations/synthetic-vendor.md",
        .date = "2026-12-19",
    },
};

void TestProductionRegistryInvariants() {
  const auto quirks = dq::ProductionQuirks();
  const auto rules = dq::ProductionRules();
  for (const dq::QuirkRule& rule : rules) {
    Check(!rule.symptom.empty(), "production rule must name a symptom");
    Check(rule.investigation_doc.find("docs/investigations/") == 0,
          "production rule must cite a docs/investigations/ document");
    Check(rule.date.size() == 10 && rule.date[4] == '-' && rule.date[7] == '-',
          "production rule must carry a YYYY-MM-DD date");
    Check(rule.min_device_id <= rule.max_device_id, "device_id range must be ordered");
    Check(rule.min_driver_version <= rule.max_driver_version,
          "driver_version range must be ordered");
    bool has_descriptor = false;
    for (const dq::QuirkDescriptor& desc : quirks) {
      if (desc.quirk == rule.quirk && !desc.name.empty()) {
        has_descriptor = true;
        break;
      }
    }
    Check(has_descriptor, "every production rule must have a named QuirkDescriptor");
  }

  // Production resolution on a Qualcomm device with no overrides succeeds cleanly.
  const dq::DriverIdentity qcom = {
      dq::kDriverIdQualcommProprietary,
      dq::kVendorIdQualcomm,
      0x43050A01u,
      512u << 22,
  };
  const dq::ResolveResult r = dq::ResolveDriverQuirks(qcom, "", "");
  if (rules.empty()) {
    Check(r.mask == 0, "empty production registry yields zero active quirks");
    Check(r.active_quirk_names.empty(), "empty production registry yields empty name list");
  }
}

void TestQualcommProprietaryMatchingAndBoundaries() {
  // Exact lower inclusive boundaries.
  const dq::DriverIdentity low_in = {
      dq::kDriverIdQualcommProprietary,
      dq::kVendorIdQualcomm,
      0x43050000u,
      512u << 22,
  };
  const dq::ResolveResult r_low =
      dq::ResolveDriverQuirks(low_in, kSyntheticDescriptors, kSyntheticRules, "", "");
  Check(r_low.Has(kTestQuirkQualcommSystem), "Qualcomm low inclusive boundary matches");
  Check(!r_low.Has(kTestQuirkTurnipRange), "Qualcomm system must not match Turnip rule");
  Check(r_low.active_quirk_names.size() == 1 &&
            r_low.active_quirk_names[0] == "qualcomm_system_example",
        "active_quirk_names matches");

  // Exact upper inclusive boundaries.
  const dq::DriverIdentity high_in = {
      dq::kDriverIdQualcommProprietary,
      dq::kVendorIdQualcomm,
      0x4405FFFFu,
      (512u << 22) | 800u,
  };
  const dq::ResolveResult r_high =
      dq::ResolveDriverQuirks(high_in, kSyntheticDescriptors, kSyntheticRules, "", "");
  Check(r_high.Has(kTestQuirkQualcommSystem), "Qualcomm high inclusive boundary matches");

  // Just below min_device_id.
  dq::DriverIdentity dev_below = low_in;
  dev_below.device_id = 0x4304FFFFu;
  Check(!dq::RuleMatches(dev_below, kSyntheticRules[0]), "device_id below min must not match");

  // Just above max_device_id.
  dq::DriverIdentity dev_above = high_in;
  dev_above.device_id = 0x44060000u;
  Check(!dq::RuleMatches(dev_above, kSyntheticRules[0]), "device_id above max must not match");

  // Just below min_driver_version.
  dq::DriverIdentity ver_below = low_in;
  ver_below.driver_version = (512u << 22) - 1u;
  Check(!dq::RuleMatches(ver_below, kSyntheticRules[0]), "driver_version below min must not match");

  // Just above max_driver_version.
  dq::DriverIdentity ver_above = high_in;
  ver_above.driver_version = ((512u << 22) | 800u) + 1u;
  Check(!dq::RuleMatches(ver_above, kSyntheticRules[0]), "driver_version above max must not match");
}

void TestMesaTurnipMatching() {
  const dq::DriverIdentity turnip_match = {
      dq::kDriverIdMesaTurnip,
      dq::kVendorIdQualcomm,
      0x43050A01u,
      0x06400000u,
  };
  const dq::ResolveResult r =
      dq::ResolveDriverQuirks(turnip_match, kSyntheticDescriptors, kSyntheticRules, "", "");
  Check(r.Has(kTestQuirkTurnipRange), "Mesa Turnip matches Turnip rule");
  Check(!r.Has(kTestQuirkQualcommSystem), "Mesa Turnip must not match Qualcomm proprietary rule");
  Check(r.active_quirk_names.size() == 1 &&
            r.active_quirk_names[0] == "turnip_version_range_example",
        "Turnip quirk name recorded");

  // Turnip version above max does not match.
  dq::DriverIdentity turnip_newer = turnip_match;
  turnip_newer.driver_version = 0x06800001u;
  const dq::ResolveResult r_newer =
      dq::ResolveDriverQuirks(turnip_newer, kSyntheticDescriptors, kSyntheticRules, "", "");
  Check(r_newer.mask == 0, "newer Turnip version outside range has no quirks");
}

void TestUnknownDriverAndWildcardDriverId() {
  // Missing VK_KHR_driver_properties (driver_id == 0) on Qualcomm vendor ID:
  // must NOT match rules that require a specific VkDriverId.
  const dq::DriverIdentity no_driver_id = {
      0u,
      dq::kVendorIdQualcomm,
      0x43050A01u,
      512u << 22,
  };
  const dq::ResolveResult r_unknown =
      dq::ResolveDriverQuirks(no_driver_id, kSyntheticDescriptors, kSyntheticRules, "", "");
  Check(r_unknown.mask == 0, "driver_id=0 must not match specific driver_id rules");

  // Completely unknown vendor/driver.
  const dq::DriverIdentity unknown_vendor = {99u, 0x1010u, 0x1234u, 150u};
  const dq::ResolveResult r_other =
      dq::ResolveDriverQuirks(unknown_vendor, kSyntheticDescriptors, kSyntheticRules, "", "");
  Check(r_other.mask == 0, "unknown vendor gets zero quirks");

  // Rule with kDriverIdAny matches even when driver_id == 0.
  const dq::DriverIdentity mali_no_drv_id = {0u, 0x13B5u, 0x9000u, 150u};
  const dq::ResolveResult r_mali =
      dq::ResolveDriverQuirks(mali_no_drv_id, kSyntheticDescriptors, kSyntheticRules, "", "");
  Check(r_mali.Has(kTestQuirkVendorWide), "kDriverIdAny rule matches driver_id=0");
}

void TestForceOnAndForceOffOverrides() {
  // Starts matching kTestQuirkQualcommSystem only.
  const dq::DriverIdentity qcom = {
      dq::kDriverIdQualcommProprietary,
      dq::kVendorIdQualcomm,
      0x43050A01u,
      512u << 22,
  };

  // Force on Turnip quirk + unknown name, force off Qualcomm quirk + duplicate.
  const dq::ResolveResult r = dq::ResolveDriverQuirks(
      qcom, kSyntheticDescriptors, kSyntheticRules,
      " turnip_version_range_example , unknown_one , vendor_wide_example ",
      " qualcomm_system_example , vendor_wide_example , unknown_two , unknown_one ");

  Check(!r.Has(kTestQuirkQualcommSystem), "force_off disables matched quirk");
  Check(r.Has(kTestQuirkTurnipRange), "force_on enables unmatched quirk");
  Check(!r.Has(kTestQuirkVendorWide), "force_off takes precedence over force_on");
  Check(r.active_quirk_names.size() == 1 &&
            r.active_quirk_names[0] == "turnip_version_range_example",
        "only forced-on quirk remains active");
  Check(r.forced_on_names.size() == 2, "two known names recorded in forced_on_names");
  Check(r.forced_off_names.size() == 2, "two known names recorded in forced_off_names");
  Check(r.unknown_override_names.size() == 2 && r.unknown_override_names[0] == "unknown_one" &&
            r.unknown_override_names[1] == "unknown_two",
        "unknown override names deduplicated in order");
}

}  // namespace

int main() {
  TestProductionRegistryInvariants();
  TestQualcommProprietaryMatchingAndBoundaries();
  TestMesaTurnipMatching();
  TestUnknownDriverAndWildcardDriverId();
  TestForceOnAndForceOffOverrides();
  std::printf("PASS: Vulkan driver quirk registry\n");
  return 0;
}
