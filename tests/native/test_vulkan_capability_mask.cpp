// Copyright 2026 Fable II Recomp contributors.
// Released under the BSD license; see LICENSE in the root for more details.
//
// Standalone unit test for Vulkan downlevel capability masking (T-051).
// Compiles without Vulkan headers, SDL, or a GPU.

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include <rex/ui/vulkan/capability_mask.h>

namespace {

namespace cm = rex::ui::vulkan::capability_mask;

void Check(bool cond, const char* msg) {
  if (!cond) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    std::exit(1);
  }
}

void TestEmptyMasksAreNoOp() {
  const uint32_t v13 = cm::MakeApiVersion(1, 3, 280);
  const std::vector<std::string> exts = {
      "VK_KHR_swapchain",
      "VK_KHR_dynamic_rendering",
      "VK_EXT_robustness2",
  };
  const cm::MaskResult r = cm::ApplyCapabilityMask(v13, exts, "", "");
  Check(!r.active, "empty cvars should be inactive");
  Check(!r.api_version_clamped, "empty cvars should not clamp apiVersion");
  Check(!r.invalid_max_api_version, "empty max_api_version is valid");
  Check(r.api_version == v13, "apiVersion unchanged when empty");
  Check(r.available_extensions == exts, "extensions unchanged when empty");
  Check(r.requested_disabled_extensions.empty(), "no requested disabled extensions");
  Check(r.masked_extensions.empty(), "no masked extensions");
  Check(!r.IsExtensionDisabled("VK_KHR_swapchain"), "no extension disabled");
}

void TestApiVersionClampingNeverRaises() {
  const std::vector<std::string> exts = {"VK_KHR_swapchain"};

  // 1.3.280 clamped to "1.1" -> 1.1.0.
  {
    const cm::MaskResult r =
        cm::ApplyCapabilityMask(cm::MakeApiVersion(1, 3, 280), exts, " 1.1 ", "");
    Check(r.active, "valid cap marks mask active");
    Check(r.api_version_clamped, "1.3.280 -> 1.1 should clamp");
    Check(!r.invalid_max_api_version, "1.1 is valid");
    Check(r.api_version == cm::MakeApiVersion(1, 1, 0), "1.3.280 clamped to 1.1.0");
  }

  // 1.3.280 clamped to explicit "1.2.100" -> 1.2.100.
  {
    const cm::MaskResult r =
        cm::ApplyCapabilityMask(cm::MakeApiVersion(1, 3, 280), exts, "1.2.100", "");
    Check(r.active, "explicit patch cap is active");
    Check(r.api_version_clamped, "1.3.280 -> 1.2.100 should clamp");
    Check(r.api_version == cm::MakeApiVersion(1, 2, 100), "clamped to 1.2.100");
  }

  // 1.1.250 with cap "1.3" -> stays 1.1.250 (never raises).
  {
    const uint32_t v11 = cm::MakeApiVersion(1, 1, 250);
    const cm::MaskResult r = cm::ApplyCapabilityMask(v11, exts, "1.3", "");
    Check(r.active, "higher cap still marks debug mask active");
    Check(!r.api_version_clamped, "must never raise 1.1.250 to 1.3");
    Check(r.api_version == v11, "apiVersion remains 1.1.250");
  }

  // 1.1.250 with cap "1.1" (no patch) -> stays 1.1.250.
  {
    const uint32_t v11 = cm::MakeApiVersion(1, 1, 250);
    const cm::MaskResult r = cm::ApplyCapabilityMask(v11, exts, "1.1", "");
    Check(r.active, "matching major.minor cap marks mask active");
    Check(!r.api_version_clamped, "matching 1.1 cap without patch does not clamp 1.1.250");
    Check(r.api_version == v11, "apiVersion remains 1.1.250");
  }

  // 1.1.250 with cap "1.1.300" -> stays 1.1.250; with "1.1.100" -> 1.1.100.
  {
    const uint32_t v11 = cm::MakeApiVersion(1, 1, 250);
    const cm::MaskResult r_hi = cm::ApplyCapabilityMask(v11, exts, "1.1.300", "");
    Check(!r_hi.api_version_clamped && r_hi.api_version == v11, "higher patch does not raise");

    const cm::MaskResult r_lo = cm::ApplyCapabilityMask(v11, exts, "1.1.100", "");
    Check(r_lo.api_version_clamped, "lower patch clamps");
    Check(r_lo.api_version == cm::MakeApiVersion(1, 1, 100), "clamped to 1.1.100");
  }

  // Variant bits preserved.
  {
    const uint32_t v_var = (2u << 29) | cm::MakeApiVersion(1, 3, 5);
    const cm::MaskResult r = cm::ApplyCapabilityMask(v_var, exts, "1.1", "");
    Check(r.api_version == ((2u << 29) | cm::MakeApiVersion(1, 1, 0)),
          "variant bits preserved on clamp");
  }
}

void TestMalformedMaxApiVersion() {
  const uint32_t v13 = cm::MakeApiVersion(1, 3, 0);
  const std::vector<std::string> exts = {"VK_KHR_swapchain"};
  const char* bad_inputs[] = {
      "abc", "1", "1.", ".1", "1.2.3.4", "1.-1", "+1.2", "1.2a", "200.0", "1.2000", "1.1.5000",
  };
  for (const char* bad : bad_inputs) {
    Check(!cm::ParseMaxApiVersion(bad).has_value(), "malformed version should fail parsing");
    const cm::MaskResult r = cm::ApplyCapabilityMask(v13, exts, bad, "");
    Check(r.invalid_max_api_version, "malformed version sets invalid_max_api_version");
    Check(!r.active, "malformed version alone does not activate mask");
    Check(!r.api_version_clamped, "malformed version does not clamp");
    Check(r.api_version == v13, "malformed version leaves apiVersion unchanged");
  }
}

void TestDisableExtensionsMasking() {
  const uint32_t v13 = cm::MakeApiVersion(1, 3, 275);
  const std::vector<std::string> exts = {
      "VK_KHR_swapchain",
      "VK_KHR_dynamic_rendering",
      "VK_EXT_custom_border_color",
      "VK_EXT_robustness2",
      "VK_EXT_fragment_shader_interlock",
  };

  const cm::MaskResult r = cm::ApplyCapabilityMask(
      v13, exts, "",
      " VK_EXT_robustness2 , , VK_KHR_dynamic_rendering, VK_EXT_nonexistent, "
      "VK_EXT_robustness2 ");

  Check(r.active, "disabled extensions activates mask");
  Check(!r.api_version_clamped, "apiVersion not clamped");
  Check(r.api_version == v13, "apiVersion preserved");

  // Requested list deduplicated in first-seen order.
  Check(r.requested_disabled_extensions.size() == 3, "3 unique requested disabled extensions");
  Check(r.requested_disabled_extensions[0] == "VK_EXT_robustness2", "req[0]");
  Check(r.requested_disabled_extensions[1] == "VK_KHR_dynamic_rendering", "req[1]");
  Check(r.requested_disabled_extensions[2] == "VK_EXT_nonexistent", "req[2]");

  // Remaining available extensions preserve driver order and never add new ones.
  Check(r.available_extensions.size() == 3, "3 extensions remain available");
  Check(r.available_extensions[0] == "VK_KHR_swapchain", "avail[0]");
  Check(r.available_extensions[1] == "VK_EXT_custom_border_color", "avail[1]");
  Check(r.available_extensions[2] == "VK_EXT_fragment_shader_interlock", "avail[2]");

  // Masked extensions record only those actually present on the driver.
  Check(r.masked_extensions.size() == 2, "2 extensions were present and masked");
  Check(r.masked_extensions[0] == "VK_KHR_dynamic_rendering", "masked[0]");
  Check(r.masked_extensions[1] == "VK_EXT_robustness2", "masked[1]");

  // IsExtensionDisabled matches both present and core-promoted names.
  Check(r.IsExtensionDisabled("VK_KHR_dynamic_rendering"), "dynamic_rendering disabled");
  Check(r.IsExtensionDisabled("VK_EXT_robustness2"), "robustness2 disabled");
  Check(r.IsExtensionDisabled("VK_EXT_nonexistent"), "nonexistent still marked disabled");
  Check(!r.IsExtensionDisabled("VK_KHR_swapchain"), "swapchain not disabled");
}

void TestCombinedMaskAndSummary() {
  const uint32_t v13 = cm::MakeApiVersion(1, 3, 280);
  const std::vector<std::string> exts = {
      "VK_KHR_swapchain",
      "VK_KHR_dynamic_rendering",
      "VK_EXT_shader_stencil_export",
  };
  const cm::MaskResult r = cm::ApplyCapabilityMask(
      v13, exts, "1.1", "VK_KHR_dynamic_rendering,VK_EXT_shader_stencil_export");
  Check(r.active, "combined mask active");
  Check(r.api_version_clamped, "combined mask clamped api");
  Check(r.api_version == cm::MakeApiVersion(1, 1, 0), "combined api is 1.1.0");
  Check(r.available_extensions.size() == 1 && r.available_extensions[0] == "VK_KHR_swapchain",
        "only swapchain remains");

  const std::string summary = cm::FormatMaskSummary(v13, r);
  Check(summary.find("1.3.280 -> 1.1.0") != std::string::npos, "summary includes api clamp");
  Check(summary.find("VK_KHR_dynamic_rendering") != std::string::npos,
        "summary includes disabled extension");
}

}  // namespace

int main() {
  TestEmptyMasksAreNoOp();
  TestApiVersionClampingNeverRaises();
  TestMalformedMaxApiVersion();
  TestDisableExtensionsMasking();
  TestCombinedMaskAndSummary();
  std::printf("PASS: Vulkan downlevel capability masking\n");
  return 0;
}
