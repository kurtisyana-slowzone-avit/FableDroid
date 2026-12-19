package org.fable2.recomp;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.regex.Pattern;
import org.json.JSONObject;

/**
 * Pure-Java parser and diagnostic formatter for {@code gpu_report.json} and Android 12+
 * {@code ApplicationExitInfo} crash records. No Android framework imports so all logic is
 * covered directly by JVM unit tests.
 */
final class GpuReport {
    static final String FILE_NAME = "gpu_report.json";
    static final String EXIT_INFO_FILE = "last_exit_info.txt";
    static final int MAX_TRACE_BYTES = 256 * 1024;

    // Mirrors android.app.ApplicationExitInfo reason codes (API 30+).
    static final int REASON_SIGNALED = 2;
    static final int REASON_LOW_MEMORY = 3;
    static final int REASON_CRASH = 4;
    static final int REASON_CRASH_NATIVE = 5;
    static final int REASON_ANR = 6;
    static final int REASON_INITIALIZATION_FAILURE = 7;
    static final int REASON_EXCESSIVE_RESOURCE_USAGE = 9;

    private static final Pattern HOST_PATH_PATTERN = Pattern.compile(
        "(?i)(?:file://[^\\s'\"<>|,;()\\[\\]{}]+|"
            + "[a-z]:[\\\\/][^\\s'\"<>|,;()\\[\\]{}]+|"
            + "\\\\\\\\[^\\s'\"<>|,;()\\[\\]{}]+|"
            + "~/[^\\s'\"<>|,;()\\[\\]{}]+|"
            + "(?<![A-Za-z0-9._/%@~:-])/(?:data|storage|sdcard|mnt|vendor|system|apex|proc|Users|home)/[^\\s'\"<>|,;()\\[\\]{}]+)"
    );

    final boolean malformed;
    final String deviceName;
    final String driverName;
    final String driverInfo;
    final Long driverVersion;
    final String loader;
    final String customDriverCvar;
    final String customDriverError;
    final String apiVersion;
    final String presentMode;
    final Long hostPageSize;
    final Integer hostApiLevel;
    final String failureStage;
    final String failureResultName;
    final Integer failureResultValue;
    final String failureDetail;

    private GpuReport(
            boolean malformed,
            String deviceName,
            String driverName,
            String driverInfo,
            Long driverVersion,
            String loader,
            String customDriverCvar,
            String customDriverError,
            String apiVersion,
            String presentMode,
            Long hostPageSize,
            Integer hostApiLevel,
            String failureStage,
            String failureResultName,
            Integer failureResultValue,
            String failureDetail) {
        this.malformed = malformed;
        this.deviceName = deviceName;
        this.driverName = driverName;
        this.driverInfo = driverInfo;
        this.driverVersion = driverVersion;
        this.loader = loader;
        this.customDriverCvar = customDriverCvar;
        this.customDriverError = customDriverError;
        this.apiVersion = apiVersion;
        this.presentMode = presentMode;
        this.hostPageSize = hostPageSize;
        this.hostApiLevel = hostApiLevel;
        this.failureStage = failureStage;
        this.failureResultName = failureResultName;
        this.failureResultValue = failureResultValue;
        this.failureDetail = failureDetail;
    }

    /** Returns {@code null} when the text is missing/blank, or a {@link GpuReport} (possibly malformed). */
    static GpuReport parse(String jsonText) {
        if (jsonText == null || jsonText.trim().isEmpty()) return null;
        try {
            JSONObject root = new JSONObject(jsonText);
            JSONObject host = root.optJSONObject("host");
            JSONObject vulkan = root.optJSONObject("vulkan");
            JSONObject device = vulkan != null ? vulkan.optJSONObject("device") : null;
            JSONObject props = device != null ? device.optJSONObject("properties") : null;
            JSONObject instance = vulkan != null ? vulkan.optJSONObject("instance") : null;
            JSONObject custom = vulkan != null ? vulkan.optJSONObject("custom_driver") : null;
            JSONObject swapchain = vulkan != null ? vulkan.optJSONObject("swapchain") : null;
            JSONObject present = swapchain != null ? swapchain.optJSONObject("present_mode") : null;
            JSONObject failure = root.optJSONObject("failure");
            JSONObject failRes = failure != null ? failure.optJSONObject("vk_result") : null;

            String api = optString(device, "api_version");
            if (api == null) api = optString(instance, "api_version");

            return new GpuReport(
                false,
                optString(device, "name"),
                optString(props, "driverName"),
                optString(props, "driverInfo"),
                optLong(device, "driver_version"),
                optString(vulkan, "loader"),
                optString(custom, "cvar"),
                optString(custom, "error"),
                api,
                optString(present, "name"),
                optLong(host, "page_size"),
                optInt(host, "android_api_level"),
                optString(failure, "stage"),
                optString(failRes, "name"),
                optInt(failRes, "value"),
                optString(failure, "detail"));
        } catch (Exception e) {
            return new GpuReport(true, null, null, null, null, null, null, null, null, null,
                null, null, null, null, null, null);
        }
    }

    boolean hasFailure() {
        return !malformed && failureStage != null && !failureStage.isEmpty();
    }

    /** Formats a compact multi-line summary for {@link DriverActivity}. */
    static String formatDriverSummary(GpuReport report) {
        if (report == null) return "Last Vulkan report: No report yet.";
        if (report.malformed) return "Last Vulkan report: Could not parse " + FILE_NAME + ".";
        StringBuilder out = new StringBuilder();
        out.append("Device: ").append(report.deviceName != null ? report.deviceName : "Unknown");
        out.append("\nDriver: ").append(report.formatDriverLine());
        out.append("\nVulkan: ").append(report.apiVersion != null ? report.apiVersion : "Unknown");
        out.append(" · Present: ").append(report.presentMode != null ? report.presentMode : "None");
        if (report.hostPageSize != null && report.hostPageSize > 0) {
            long kb = report.hostPageSize / 1024L;
            out.append(" · Page size: ").append(kb > 0 ? kb + " KB" : report.hostPageSize + " B");
        }
        if (report.hasFailure()) {
            out.append("\nLast failure: ").append(report.shortFailureReason());
        }
        return out.toString();
    }

    private String formatDriverLine() {
        StringBuilder sb = new StringBuilder();
        if (driverName != null) {
            sb.append(driverName);
            if (driverInfo != null) sb.append(" (").append(driverInfo).append(')');
            else if (driverVersion != null) sb.append(" (").append(formatDriverVersion(driverVersion)).append(')');
        } else if (driverVersion != null) {
            sb.append("version ").append(formatDriverVersion(driverVersion));
        } else {
            sb.append("Unknown");
        }
        if (loader != null) sb.append(" [").append(loader).append(']');
        return sb.toString();
    }

    private static String formatDriverVersion(long raw) {
        return String.format(Locale.ROOT, "0x%x", raw);
    }

    private String shortFailureReason() {
        StringBuilder sb = new StringBuilder();
        sb.append(failureStage);
        if (failureResultName != null) {
            sb.append(" (").append(failureResultName);
            if (failureResultValue != null) sb.append(" / ").append(failureResultValue);
            sb.append(')');
        }
        if (failureDetail != null) sb.append(": ").append(failureDetail);
        return sb.toString();
    }

    /** Human-readable failure text for the launcher status card, or {@code null} if healthy. */
    String failureSummary() {
        if (!hasFailure()) return null;
        return "Last launch failed during Vulkan " + shortFailureReason() + ". "
            + "Try the Compatibility profile under Graphics, or switch drivers in GPU drivers / downloads.";
    }

    static boolean isAbnormalExitReason(int reason) {
        return reason == REASON_CRASH
            || reason == REASON_CRASH_NATIVE
            || reason == REASON_ANR
            || reason == REASON_LOW_MEMORY
            || reason == REASON_INITIALIZATION_FAILURE
            || reason == REASON_EXCESSIVE_RESOURCE_USAGE
            || reason == REASON_SIGNALED;
    }

    static String exitReasonName(int reason) {
        switch (reason) {
            case REASON_SIGNALED: return "SIGNALED";
            case REASON_LOW_MEMORY: return "LOW_MEMORY";
            case REASON_CRASH: return "CRASH";
            case REASON_CRASH_NATIVE: return "CRASH_NATIVE";
            case REASON_ANR: return "ANR";
            case REASON_INITIALIZATION_FAILURE: return "INITIALIZATION_FAILURE";
            case REASON_EXCESSIVE_RESOURCE_USAGE: return "EXCESSIVE_RESOURCE_USAGE";
            default: return "REASON_" + reason;
        }
    }

    static String signalName(int signal) {
        switch (signal) {
            case 4: return "SIGILL";
            case 6: return "SIGABRT";
            case 7: return "SIGBUS";
            case 8: return "SIGFPE";
            case 9: return "SIGKILL";
            case 11: return "SIGSEGV";
            default: return signal > 0 ? "signal " + signal : "";
        }
    }

    /** Replaces absolute device/host file paths with {@code <path>} so logs stay privacy-safe. */
    static String scrubPaths(String text) {
        if (text == null || text.isEmpty()) return "";
        return HOST_PATH_PATTERN.matcher(text).replaceAll("<path>");
    }

    /** Reads at most {@code maxBytes} from {@code in}, marking truncation if more data remained. */
    static BoundedRead readBounded(InputStream in, int maxBytes) throws IOException {
        if (in == null || maxBytes <= 0) return new BoundedRead("", false);
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        byte[] buf = new byte[8192];
        boolean truncated = false;
        int remaining = maxBytes;
        while (remaining > 0) {
            int n = in.read(buf, 0, Math.min(buf.length, remaining));
            if (n < 0) break;
            out.write(buf, 0, n);
            remaining -= n;
        }
        if (remaining == 0 && in.read() != -1) truncated = true;
        return new BoundedRead(out.toString(StandardCharsets.UTF_8.name()), truncated);
    }

    static final class BoundedRead {
        final String text;
        final boolean truncated;
        BoundedRead(String text, boolean truncated) {
            this.text = text;
            this.truncated = truncated;
        }
    }

    /** Pure-Java representation of an abnormal Android 12+ {@code ApplicationExitInfo} record. */
    static final class ExitDiagnostic {
        final int reason;
        final int status;
        final long timestampMs;
        final String description;
        final String traceText;
        final boolean traceTruncated;

        ExitDiagnostic(int reason, int status, long timestampMs, String description,
                String traceText, boolean traceTruncated) {
            this.reason = reason;
            this.status = status;
            this.timestampMs = timestampMs;
            this.description = description == null ? "" : description.trim();
            this.traceText = traceText == null ? "" : traceText;
            this.traceTruncated = traceTruncated;
        }

        boolean isAbnormal() { return isAbnormalExitReason(reason); }

        String launcherSummary() {
            if (!isAbnormal()) return null;
            if (reason == REASON_LOW_MEMORY) {
                return "Last launch was stopped by Android due to low memory. Close background apps, keep Resolution scale at 1x, and try again.";
            }
            if (reason == REASON_ANR) {
                return "Last launch stopped responding (ANR). Try Compatibility profile under Graphics, or switch drivers in GPU drivers / downloads.";
            }
            if (reason == REASON_CRASH_NATIVE || reason == REASON_SIGNALED) {
                String sig = signalName(status);
                String kind = sig.isEmpty() ? "native crash" : "native crash (" + sig + ")";
                return "Last launch exited with a " + kind + ". Try Compatibility profile under Graphics, or switch drivers in GPU drivers / downloads.";
            }
            String extra = description.isEmpty() ? "" : ": " + scrubPaths(description);
            return "Last launch exited unexpectedly (" + exitReasonName(reason) + extra
                + "). Try Compatibility profile under Graphics, or switch drivers in GPU drivers / downloads.";
        }

        String formatReportFile() {
            StringBuilder sb = new StringBuilder();
            sb.append("reason=").append(exitReasonName(reason)).append(" (").append(reason).append(")\n");
            sb.append("status=").append(status);
            String sig = (reason == REASON_CRASH_NATIVE || reason == REASON_SIGNALED) ? signalName(status) : "";
            if (!sig.isEmpty()) sb.append(" (").append(sig).append(')');
            sb.append('\n');
            sb.append("timestamp_ms=").append(timestampMs).append('\n');
            if (!description.isEmpty()) {
                sb.append("description=").append(scrubPaths(description)).append('\n');
            }
            if (!traceText.isEmpty()) {
                sb.append("\n--- trace ---\n");
                sb.append(scrubPaths(traceText));
                if (!traceText.endsWith("\n")) sb.append('\n');
                if (traceTruncated) sb.append("[truncated to ").append(MAX_TRACE_BYTES).append(" bytes]\n");
            }
            return sb.toString();
        }
    }

    /** Finds the newest {@code *.log} file in {@code root/logs/} or {@code root/}, never descending into saves or game data. */
    static File newestLog(File root) {
        if (root == null || !root.isDirectory()) return null;
        File best = null;
        long bestTime = Long.MIN_VALUE;
        for (File dir : new File[] { new File(root, "logs"), root }) {
            File[] children = dir.isDirectory() ? dir.listFiles() : null;
            if (children == null) continue;
            for (File f : children) {
                if (!f.isFile() || !f.getName().toLowerCase(Locale.ROOT).endsWith(".log")) continue;
                long t = f.lastModified();
                if (best == null || t > bestTime || (t == bestTime && f.getName().compareTo(best.getName()) > 0)) {
                    best = f;
                    bestTime = t;
                }
            }
        }
        return best;
    }

    /**
     * Collects the on-disk files included in "Share diagnostics": {@code gpu_report.json},
     * the newest {@code .log}, {@code fable_2.toml}, and {@code fable2_config.toml}.
     * Never includes {@code saves/}, {@code data/}, {@code default.xex}, or {@code nxeart/}.
     */
    static List<File> collectDiagnosticFiles(File root) {
        List<File> files = new ArrayList<>();
        if (root == null || !root.isDirectory()) return files;
        File report = new File(root, FILE_NAME);
        if (report.isFile()) files.add(report);
        File log = newestLog(root);
        if (log != null && log.isFile()) files.add(log);
        File engineConfig = new File(root, "fable_2.toml");
        if (engineConfig.isFile()) files.add(engineConfig);
        File gameConfig = new File(root, "fable2_config.toml");
        if (gameConfig.isFile()) files.add(gameConfig);
        return files;
    }

    private static String optString(JSONObject obj, String key) {
        if (obj == null || !obj.has(key) || obj.isNull(key)) return null;
        String v = obj.optString(key, null);
        return (v == null || v.isEmpty()) ? null : v;
    }

    private static Long optLong(JSONObject obj, String key) {
        if (obj == null || !obj.has(key) || obj.isNull(key)) return null;
        Object raw = obj.opt(key);
        return raw instanceof Number ? ((Number) raw).longValue() : null;
    }

    private static Integer optInt(JSONObject obj, String key) {
        if (obj == null || !obj.has(key) || obj.isNull(key)) return null;
        Object raw = obj.opt(key);
        return raw instanceof Number ? ((Number) raw).intValue() : null;
    }
}
