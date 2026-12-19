package org.fable2.recomp;

import static org.junit.Assert.*;

import java.io.ByteArrayInputStream;
import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.TemporaryFolder;

public final class GpuReportTest {
    @Rule
    public final TemporaryFolder tmp = new TemporaryFolder();

    @Test
    public void parsesCompleteReportAndFormatsDriverSummary() {
        String json = "{\n"
            + "  \"schema_version\": 1,\n"
            + "  \"host\": { \"page_size\": 16384, \"android_api_level\": 36 },\n"
            + "  \"vulkan\": {\n"
            + "    \"loader\": \"custom\",\n"
            + "    \"device\": {\n"
            + "      \"name\": \"Turnip Adreno (TM) 840\",\n"
            + "      \"api_version\": \"1.4.363\",\n"
            + "      \"driver_version\": 113246208,\n"
            + "      \"properties\": {\n"
            + "        \"driverName\": \"turnip Mesa driver\",\n"
            + "        \"driverInfo\": \"Mesa 27.0.0\"\n"
            + "      }\n"
            + "    },\n"
            + "    \"swapchain\": {\n"
            + "      \"present_mode\": { \"value\": 1, \"name\": \"Mailbox\" }\n"
            + "    }\n"
            + "  }\n"
            + "}\n";

        GpuReport report = GpuReport.parse(json);
        assertNotNull(report);
        assertFalse(report.malformed);
        assertFalse(report.hasFailure());
        assertNull(report.failureSummary());
        assertEquals("Turnip Adreno (TM) 840", report.deviceName);
        assertEquals("turnip Mesa driver", report.driverName);
        assertEquals("1.4.363", report.apiVersion);
        assertEquals("Mailbox", report.presentMode);
        assertEquals(Long.valueOf(16384L), report.hostPageSize);

        String summary = GpuReport.formatDriverSummary(report);
        assertTrue(summary.contains("Turnip Adreno (TM) 840"));
        assertTrue(summary.contains("turnip Mesa driver (Mesa 27.0.0) [custom]"));
        assertTrue(summary.contains("Vulkan: 1.4.363"));
        assertTrue(summary.contains("Present: Mailbox"));
        assertTrue(summary.contains("Page size: 16 KB"));
    }

    @Test
    public void parsesFailureReportAndSuggestsCompatibilityOrOtherDriver() {
        String json = "{\n"
            + "  \"schema_version\": 1,\n"
            + "  \"vulkan\": { \"loader\": \"system\", \"device\": { \"name\": \"Adreno (TM) 830\" } },\n"
            + "  \"failure\": {\n"
            + "    \"stage\": \"swapchain\",\n"
            + "    \"vk_result\": { \"value\": -1000001004, \"name\": \"ErrorOutOfDateKHR\" },\n"
            + "    \"detail\": \"vkCreateSwapchainKHR failed\"\n"
            + "  }\n"
            + "}\n";

        GpuReport report = GpuReport.parse(json);
        assertNotNull(report);
        assertFalse(report.malformed);
        assertTrue(report.hasFailure());
        String summary = report.failureSummary();
        assertNotNull(summary);
        assertTrue(summary.contains("swapchain"));
        assertTrue(summary.contains("ErrorOutOfDateKHR"));
        assertTrue(summary.contains("Compatibility"));
        assertTrue(summary.contains("GPU drivers"));
        assertTrue(GpuReport.formatDriverSummary(report).contains("Last failure: swapchain"));
    }

    @Test
    public void handlesMissingAndMalformedReportsGracefully() {
        assertNull(GpuReport.parse(null));
        assertNull(GpuReport.parse("   \n\t "));
        assertEquals("Last Vulkan report: No report yet.", GpuReport.formatDriverSummary(null));

        GpuReport bad = GpuReport.parse("{not valid json");
        assertNotNull(bad);
        assertTrue(bad.malformed);
        assertFalse(bad.hasFailure());
        assertNull(bad.failureSummary());
        assertTrue(GpuReport.formatDriverSummary(bad).contains("Could not parse"));
    }

    @Test
    public void formatsNativeCrashLowMemoryAndAnrExitsAndScrubsPaths() throws Exception {
        GpuReport.ExitDiagnostic segv = new GpuReport.ExitDiagnostic(
            GpuReport.REASON_CRASH_NATIVE, 11, 1700000000000L,
            "Native crash in /data/user/0/org.fable2.recomp/files/gpu_drivers/turnip/libvulkan_freedreno.so",
            "backtrace: #00 pc 0x1234 /vendor/lib64/hw/vulkan.adreno.so\n"
                + "host: C:\\Users\\Arbiter\\Projects\\FableDroid\\src\\main.cpp\n",
            false);
        assertTrue(segv.isAbnormal());
        String msg = segv.launcherSummary();
        assertNotNull(msg);
        assertTrue(msg.contains("SIGSEGV"));
        assertTrue(msg.contains("Compatibility"));

        String fileText = segv.formatReportFile();
        assertTrue(fileText.contains("CRASH_NATIVE"));
        assertTrue(fileText.contains("SIGSEGV"));
        assertFalse(fileText.contains("/data/user/0/"));
        assertFalse(fileText.contains("/vendor/lib64/"));
        assertFalse(fileText.contains("C:\\Users\\Arbiter"));
        assertTrue(fileText.contains("<path>"));

        GpuReport.ExitDiagnostic lmk = new GpuReport.ExitDiagnostic(
            GpuReport.REASON_LOW_MEMORY, 0, 1700000001000L, "lmk", "", false);
        assertTrue(lmk.launcherSummary().contains("low memory"));

        GpuReport.ExitDiagnostic anr = new GpuReport.ExitDiagnostic(
            GpuReport.REASON_ANR, 0, 1700000002000L, "Input dispatching timed out", "", false);
        assertTrue(anr.launcherSummary().contains("ANR"));

        GpuReport.ExitDiagnostic normal = new GpuReport.ExitDiagnostic(
            1, 0, 1700000003000L, "normal exit", "", false);
        assertFalse(normal.isAbnormal());
        assertNull(normal.launcherSummary());
    }

    @Test
    public void boundedReadCapsOversizedTraces() throws Exception {
        byte[] payload = new byte[32];
        Arrays.fill(payload, (byte) 'A');
        GpuReport.BoundedRead read = GpuReport.readBounded(new ByteArrayInputStream(payload), 10);
        assertEquals("AAAAAAAAAA", read.text);
        assertTrue(read.truncated);

        GpuReport.BoundedRead exact = GpuReport.readBounded(
            new ByteArrayInputStream("hello".getBytes(StandardCharsets.UTF_8)), 10);
        assertEquals("hello", exact.text);
        assertFalse(exact.truncated);
    }

    @Test
    public void diagnosticFileCollectionIncludesOnlyAllowedFilesAndNewestLog() throws Exception {
        File root = tmp.newFolder("files");
        File logs = new File(root, "logs");
        File saves = new File(root, "saves");
        File data = new File(root, "data");
        assertTrue(logs.mkdirs());
        assertTrue(saves.mkdirs());
        assertTrue(data.mkdirs());

        File report = new File(root, GpuReport.FILE_NAME);
        File oldLog = new File(logs, "fable_2_001.log");
        File newLog = new File(logs, "fable_2_002.log");
        File engineCfg = new File(root, "fable_2.toml");
        File gameCfg = new File(root, "fable2_config.toml");
        File saveFile = new File(saves, "hero.sav");
        File xexFile = new File(root, "default.xex");
        File dataFile = new File(data, "levels.bnk");

        for (File f : Arrays.asList(report, oldLog, newLog, engineCfg, gameCfg, saveFile, xexFile, dataFile)) {
            Files.write(f.toPath(), "x".getBytes(StandardCharsets.UTF_8));
        }
        assertTrue(oldLog.setLastModified(100_000L));
        assertTrue(newLog.setLastModified(200_000L));

        List<File> collected = GpuReport.collectDiagnosticFiles(root);
        List<String> names = new ArrayList<>();
        for (File f : collected) names.add(f.getName());
        assertEquals(Arrays.asList("gpu_report.json", "fable_2_002.log", "fable_2.toml", "fable2_config.toml"), names);
    }
}
