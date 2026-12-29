package org.fable2.recomp;

import android.app.Activity;
import android.app.AlertDialog;
import android.os.Bundle;
import android.widget.*;
import java.io.File;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.atomic.AtomicLong;

public final class DriverActivity extends Activity {
    private static final class InstalledDriver {
        final String id;
        final String label;
        InstalledDriver(String id, String label) {
            this.id = id;
            this.label = label;
        }
    }

    private static final class DriverSnapshot {
        final String renderer;
        final String selectedDriver;
        final GpuReport report;
        final List<InstalledDriver> installed;

        DriverSnapshot(String renderer, String selectedDriver, GpuReport report, List<InstalledDriver> installed) {
            this.renderer = renderer;
            this.selectedDriver = selectedDriver;
            this.report = report;
            this.installed = installed;
        }
    }

    private static final class ChoiceButton {
        final Button button;
        final String label;
        final String driverId;

        ChoiceButton(Button button, String label, String driverId) {
            this.button = button;
            this.label = label;
            this.driverId = driverId;
        }
    }

    private LinearLayout content;
    private LinearLayout dynamicSection;
    private TextView detectedGpuText;
    private TextView status;
    private Thread worker;
    private Settings settings;
    private DriverSnapshot cachedSnapshot;
    private final List<ChoiceButton> choiceButtons = new ArrayList<>();
    private final AtomicLong loadGeneration = new AtomicLong();

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        settings = new Settings(this);
        buildShell();
        loadDrivers();
    }

    private void buildShell() {
        ScrollView scroll = new ScrollView(this);
        content = new LinearLayout(this);
        content.setOrientation(LinearLayout.VERTICAL);
        int pad = Ui.dp(this, 24);
        content.setPadding(pad, pad, pad, pad);
        content.setBackgroundColor(Ui.BACKGROUND);
        scroll.addView(content);
        setContentView(scroll);

        content.addView(Ui.title(this, "GPU drivers"));
        content.addView(Ui.text(this, "Choose a driver for the next game launch. Turnip is for supported Adreno GPUs; use System on other GPUs. Gen8 packages target Adreno 8xx. A newer driver may not run faster.", 14, Ui.MUTED, false));
        String cachedRenderer = GpuDetector.cachedRenderer();
        detectedGpuText = Ui.text(this, "Detected GPU: " + (cachedRenderer == null
            ? "Detecting\u2026"
            : (cachedRenderer.isEmpty() ? "Unknown (System recommended)" : cachedRenderer)), 14, Ui.MUTED, false);
        content.addView(detectedGpuText);
        status = Ui.text(this, "Selected: Loading\u2026", 14, Ui.GOLD, false);
        content.addView(status);

        dynamicSection = new LinearLayout(this);
        dynamicSection.setOrientation(LinearLayout.VERTICAL);
        content.addView(dynamicSection);

        Button back = Ui.secondary(this, "Back");
        back.setOnClickListener(v -> finish());
        content.addView(back);
    }

    private void loadDrivers() {
        final long gen = loadGeneration.incrementAndGet();
        LauncherIo.executor().execute(() -> {
            String renderer = GpuDetector.renderer();
            String selected = settings.driver(renderer);
            File extRoot = getExternalFilesDir(null);
            GpuReport report = extRoot != null ? readGpuReport(new File(extRoot, GpuReport.FILE_NAME)) : null;
            List<InstalledDriver> installed = new ArrayList<>();
            File[] dirs = new File(getFilesDir(), "gpu_drivers").listFiles();
            if (dirs != null) {
                for (File dir : dirs) {
                    if (dir.getName().matches("download-[a-f0-9]{64}")) {
                        try {
                            installed.add(new InstalledDriver(dir.getName(), DriverStore.validate(dir)));
                        } catch (Exception ignored) {}
                    }
                }
            }
            DriverSnapshot snapshot = new DriverSnapshot(renderer, selected, report, installed);
            runOnUiThread(() -> renderSnapshot(gen, snapshot));
        });
    }

    private void renderSnapshot(long gen, DriverSnapshot snapshot) {
        if (isFinishing() || isDestroyed() || gen != loadGeneration.get()) return;
        cachedSnapshot = snapshot;
        String renderer = snapshot.renderer;
        detectedGpuText.setText("Detected GPU: " + (renderer.isEmpty() ? "Unknown (System recommended)" : renderer));

        dynamicSection.removeAllViews();
        choiceButtons.clear();

        GpuReport report = snapshot.report;
        LinearLayout reportCard = Ui.card(this);
        reportCard.addView(Ui.title(this, "Last Vulkan report"));
        reportCard.addView(Ui.text(this, GpuReport.formatDriverSummary(report), 13,
            report != null && report.hasFailure() ? Ui.WARN : Ui.MUTED, false));
        dynamicSection.addView(reportCard, Ui.fill(this, 10));

        dynamicSection.addView(Ui.title(this, "Recommended for " + DriverPolicy.family(renderer)));
        dynamicSection.addView(Ui.text(this, DriverPolicy.recommendation(renderer), 14, Ui.MUTED, false));
        dynamicSection.addView(Ui.text(this, "Recommendations are based on GPU family and available testing, not a benchmark of your device.", 12, Ui.MUTED, false));
        String recommended = DriverPolicy.defaultDriver(renderer);
        choice(recommended.isEmpty() ? "Use System (recommended)" : "Use bundled Turnip (recommended)", recommended);

        dynamicSection.addView(Ui.title(this, "Manual selection"));
        choice("System driver", "");
        choice("Bundled Turnip (Adreno 7xx; tested on Thor)", Settings.BUNDLED_DRIVER);
        for (InstalledDriver driver : snapshot.installed) {
            choice(driver.label, driver.id);
        }

        Button download = Ui.primary(this, "Check for driver downloads");
        dynamicSection.addView(download);
        download.setOnClickListener(v -> work(() -> {
            List<DriverStore.Release> releases = DriverStore.releases();
            runOnUiThread(() -> {
                if (isFinishing() || isDestroyed()) return;
                if (releases.isEmpty()) { status.setText("No verified Turnip downloads found."); return; }
                showDownloads(releases, renderer, true);
                status.setText("Downloads loaded. Matching packages are experimental until tested with Fable II on your device.");
            });
        }, "Checking GitHub releases\u2026"));

        dynamicSection.addView(Ui.text(this, "Source: " + DriverStore.SOURCE + "\nDownloads are checksum-verified and installed automatically. Your bundled driver stays available.", 12, Ui.MUTED, false));

        updateSelectionUi(snapshot.selectedDriver);
    }

    private String labelForDriver(String driverId) {
        if (driverId.isEmpty()) return "System driver";
        if (driverId.startsWith("download-")) {
            DriverSnapshot snap = cachedSnapshot;
            if (snap != null) {
                for (InstalledDriver driver : snap.installed) {
                    if (driver.id.equals(driverId)) return driver.label;
                }
            }
            return "Unavailable driver \u2014 choose another below";
        }
        return "Bundled Turnip";
    }

    private void updateSelectionUi(String selectedId) {
        status.setText("Selected: " + labelForDriver(selectedId));
        for (ChoiceButton item : choiceButtons) {
            item.button.setText(item.label + (selectedId.equals(item.driverId) ? " \u2713" : ""));
        }
    }

    private void showDownloads(List<DriverStore.Release> releases, String renderer, boolean matchingOnly) {
        List<DriverStore.Release> shown = new ArrayList<>();
        for (DriverStore.Release release : releases)
            if (!matchingOnly || DriverPolicy.matchingDownload(renderer, release.name())) shown.add(release);
        AlertDialog.Builder dialog = new AlertDialog.Builder(this)
            .setTitle(matchingOnly ? "Recommended downloads · experimental" : "All Turnip downloads · manual selection")
            .setNegativeButton("Cancel", null);
        if (shown.isEmpty()) dialog.setMessage("No matching downloads for " + DriverPolicy.family(renderer)
            + ". Use System. Turnip packages are for supported Adreno GPUs.");
        else dialog.setItems(shown.stream().map(r -> r.name() +
            (matchingOnly ? " (GPU family match; experimental)" : " (compatibility unverified)")).toArray(String[]::new),
            (d, index) -> {
                DriverStore.Release release = shown.get(index);
                new AlertDialog.Builder(this).setTitle("Download and use this driver?")
                    .setMessage(release.name() + "\n\n" + (DriverPolicy.matchingDownload(renderer, release.name())
                        ? "Matches your GPU family, but has not been verified with Fable II on your device."
                        : "This package is not a verified match for your GPU. It may fail to launch or render correctly.")
                        + " Your current selection changes only after installation succeeds.")
                    .setNegativeButton("Cancel", null)
                    .setPositiveButton("Download and use", (confirm, which) -> work(() -> {
                        String id = DriverStore.install(getApplicationContext(), release);
                        DriverStore.check(); settings.setDriver(id);
                        runOnUiThread(() -> { if (!isFinishing() && !isDestroyed()) loadDrivers(); });
                    }, "Downloading and verifying driver\u2026")).show();
            });
        if (matchingOnly) dialog.setNeutralButton("All packages", (d, which) -> showDownloads(releases, renderer, false));
        dialog.show();
    }

    private void choice(String label, String id) {
        Button b = Ui.secondary(this, label);
        dynamicSection.addView(b);
        choiceButtons.add(new ChoiceButton(b, label, id));
        b.setOnClickListener(v -> {
            if (worker != null && worker.isAlive()) return;
            settings.setDriver(id);
            updateSelectionUi(id);
        });
    }

    interface Job { void run() throws Exception; }
    private void work(Job job, String message) {
        if (worker != null && worker.isAlive()) return;
        status.setText(message);
        worker = new Thread(() -> {
            try { job.run(); }
            catch (Exception e) {
                runOnUiThread(() -> {
                    if (!isFinishing() && !isDestroyed())
                        status.setText("Could not install/check driver: " + e.getMessage() + ". Current driver kept.");
                });
            }
        }, "DriverDownload");
        worker.start();
    }

    private static GpuReport readGpuReport(File file) {
        if (!file.isFile() || file.length() > 2L * 1024 * 1024) return null;
        try {
            byte[] bytes = java.nio.file.Files.readAllBytes(file.toPath());
            return GpuReport.parse(new String(bytes, java.nio.charset.StandardCharsets.UTF_8));
        } catch (Exception e) {
            return GpuReport.parse("{");
        }
    }

    @Override protected void onDestroy() { if (worker != null) worker.interrupt(); super.onDestroy(); }
}
