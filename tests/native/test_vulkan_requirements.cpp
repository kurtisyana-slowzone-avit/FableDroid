// Standalone unit tests for the table-driven Vulkan startup requirements check (T-024).
// Needs no GPU, Vulkan SDK, or game files.

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include <rex/ui/vulkan/requirements.h>

namespace {

using rex::ui::vulkan::requirements::Capabilities;
using rex::ui::vulkan::requirements::CheckRequirements;
using rex::ui::vulkan::requirements::FormatMissingRequirements;
using rex::ui::vulkan::requirements::MakeApiVersion;

void Check(bool cond, const char* msg) {
  if (!cond) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    std::exit(1);
  }
}

bool ContainsSubstring(const std::vector<std::string>& items, const char* needle) {
  for (const auto& item : items) {
    if (item.find(needle) != std::string::npos) {
      return true;
    }
  }
  return false;
}

Capabilities BaselineVulkan11Device() {
  Capabilities caps;
  caps.api_version = MakeApiVersion(1, 1, 0);
  caps.min_api_version = MakeApiVersion(1, 1, 0);
  caps.with_gpu_emulation = true;
  caps.with_swapchain = true;
  caps.independent_blend = true;
  caps.fragment_stores_and_atomics = true;
  caps.vertex_pipeline_stores_and_atomics = true;
  caps.geometry_shader = false;
  caps.require_geometry_shader = false;
  caps.fill_mode_non_solid = false;
  caps.require_fill_mode_non_solid = false;
  caps.ext_khr_swapchain = true;
  caps.has_graphics_compute_queue = true;
  caps.has_present_queue = true;
  caps.host_page_size = 4096;
  caps.enforce_4kb_host_pages = true;
  return caps;
}

}  // namespace

int main() {
  // 1. Baseline Vulkan 1.1 device with no optional extensions passes cleanly.
  {
    const auto missing = CheckRequirements(BaselineVulkan11Device());
    Check(missing.empty(), "baseline Vulkan 1.1 device should satisfy all requirements");
  }

  // 2. Vulkan 1.0 device fails when 1.1 floor is enforced.
  {
    Capabilities caps = BaselineVulkan11Device();
    caps.api_version = MakeApiVersion(1, 0, 128);
    const auto missing = CheckRequirements(caps);
    Check(missing.size() == 1, "Vulkan 1.0 device should report exactly 1 missing item");
    Check(ContainsSubstring(missing, "1.0.128") && ContainsSubstring(missing, "1.1.0"),
          "API version failure should include reported and minimum versions");
  }

  // 3. 16 KB host kernel page size fails cleanly while T-065 is open.
  {
    Capabilities caps = BaselineVulkan11Device();
    caps.host_page_size = 16384;
    const auto missing = CheckRequirements(caps);
    Check(missing.size() == 1, "16 KB host page size should fail when enforced");
    Check(ContainsSubstring(missing, "16384") && ContainsSubstring(missing, "4096"),
          "host page size failure should name both 16384 and 4096");
  }

  // 4. Multiple missing items are all returned in one pass.
  {
    Capabilities caps = BaselineVulkan11Device();
    caps.independent_blend = false;
    caps.fragment_stores_and_atomics = false;
    caps.vertex_pipeline_stores_and_atomics = false;
    caps.ext_khr_swapchain = false;
    caps.has_graphics_compute_queue = false;
    caps.has_present_queue = false;
    const auto missing = CheckRequirements(caps);
    Check(missing.size() == 6, "all 6 missing hard requirements should be reported together");
    const std::string formatted = FormatMissingRequirements(missing);
    Check(formatted.find("independentBlend") != std::string::npos, "missing independentBlend");
    Check(formatted.find("fragmentStoresAndAtomics") != std::string::npos,
          "missing fragmentStoresAndAtomics");
    Check(formatted.find("vertexPipelineStoresAndAtomics") != std::string::npos,
          "missing vertexPipelineStoresAndAtomics");
    Check(formatted.find("VK_KHR_swapchain") != std::string::npos, "missing VK_KHR_swapchain");
    Check(formatted.find("graphics and compute queue") != std::string::npos,
          "missing graphics/compute queue");
    Check(formatted.find("presentation") != std::string::npos, "missing present queue");
  }

  // 5. Conditional rules (geometryShader / fillModeNonSolid / without swapchain or GPU emulation).
  {
    Capabilities caps = BaselineVulkan11Device();
    caps.require_geometry_shader = true;
    caps.require_fill_mode_non_solid = true;
    auto missing = CheckRequirements(caps);
    Check(missing.size() == 2, "required geometryShader + fillModeNonSolid should report 2 items");

    caps.with_gpu_emulation = false;
    caps.independent_blend = false;
    caps.fragment_stores_and_atomics = false;
    caps.vertex_pipeline_stores_and_atomics = false;
    caps.with_swapchain = false;
    caps.ext_khr_swapchain = false;
    caps.has_present_queue = false;
    missing = CheckRequirements(caps);
    Check(missing.empty(),
          "GPU-emulation and swapchain rules should not trigger when disabled");
  }

  std::puts("PASS: Vulkan startup requirements check");
  return 0;
}
