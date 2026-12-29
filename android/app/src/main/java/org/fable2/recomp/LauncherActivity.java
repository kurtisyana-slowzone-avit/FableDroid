package org.fable2.recomp;

import android.app.Activity;
import android.app.ActivityManager;
import android.app.ApplicationExitInfo;
import android.content.Intent;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;
import android.os.StatFs;
import android.view.Gravity;
import android.view.View;
import android.view.WindowManager;
import android.widget.*;
import java.io.*;
import java.nio.channels.FileChannel;
import java.security.MessageDigest;
import java.util.List;
import java.util.concurrent.atomic.AtomicLong;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;
import java.util.zip.ZipOutputStream;

public final class LauncherActivity extends Activity {
    private static final int PICK_ISO = 1, PICK_ZIP = 2, EXPORT_SAVES = 3, EXPORT_DIAGNOSTICS = 4;
    private static final String PREF_LAST_LAUNCH_TS = "last_launch_ts";
    private Settings settings;
    private TextView status, version, diagnosticWarning;
    private Button playButton, isoButton, zipButton, cancelButton;
    private ProgressBar progress;
    private LinearLayout settingsColumn, welcome, overridesBox;
    private TextView profileLabel, overridesText;
    private volatile boolean cancelImport, importing;
    private boolean hashing, launching, lastKnownReady;
    private final AtomicLong refreshGeneration = new AtomicLong();

    private File root() { return getExternalFilesDir(null); }

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        settings = new Settings(this);
        getWindow().setStatusBarColor(Ui.BACKGROUND);
        getWindow().setNavigationBarColor(Ui.BACKGROUND);
        LauncherIo.executor().execute(() -> {
            try {
                Settings.installBundledDriver(this);
                boolean benchmark = BuildConfig.DEBUG && getIntent().getBooleanExtra("benchmark", false);
                if (benchmark && gameReady(root())) {
                    runOnUiThread(() -> {
                        if (!isFinishing() && !isDestroyed())
                            startActivity(new Intent(this, GameActivity.class).putExtra("benchmark", true));
                    });
                }
            }
            catch (IOException error) {
                runOnUiThread(() -> {
                    if (!isFinishing() && !isDestroyed()) toast("GPU driver install failed: " + error.getMessage());
                });
            }
        });
        build();
        refresh();
    }

    @Override protected void onResume() { super.onResume(); if (!importing) refresh(); }

    private void build() {
        int pad = Ui.dp(this, 20);
        LinearLayout screen = new LinearLayout(this);
        screen.setOrientation(LinearLayout.HORIZONTAL);
        GradientDrawable bg = new GradientDrawable(GradientDrawable.Orientation.TL_BR,
            new int[] { 0xFF143034, Ui.BACKGROUND, 0xFF070F10 });
        screen.setBackground(bg);
        screen.setPadding(pad, pad, pad, pad);

        // Left: identity, status and the main actions.
        LinearLayout left = new LinearLayout(this);
        left.setOrientation(LinearLayout.VERTICAL);
        left.setGravity(Gravity.CENTER_HORIZONTAL);
        ImageView icon = new ImageView(this);
        icon.setImageResource(R.mipmap.ic_launcher);
        left.addView(icon, new LinearLayout.LayoutParams(Ui.dp(this, 72), Ui.dp(this, 72)));
        TextView name = Ui.text(this, "Fable II", 28, Ui.IVORY, true);
        name.setGravity(Gravity.CENTER);
        left.addView(name, Ui.fill(this, 4));
        TextView subtitle = Ui.text(this, "Native recompilation for Android", 14, Ui.GOLD, false);
        subtitle.setGravity(Gravity.CENTER);
        left.addView(subtitle, Ui.fill(this, 2));

        LinearLayout statusCard = Ui.card(this);
        status = Ui.text(this, "Checking game files\u2026", 15, Ui.IVORY, false);
        version = Ui.text(this, "", 13, Ui.MUTED, false);
        version.setPadding(0, Ui.dp(this, 4), 0, 0);
        diagnosticWarning = Ui.text(this, "", 13, Ui.WARN, false);
        diagnosticWarning.setPadding(0, Ui.dp(this, 6), 0, 0);
        diagnosticWarning.setVisibility(View.GONE);
        progress = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        progress.setProgressTintList(android.content.res.ColorStateList.valueOf(Ui.GOLD));
        progress.setMax(1000);
        progress.setVisibility(View.GONE);
        statusCard.addView(status);
        statusCard.addView(version);
        statusCard.addView(diagnosticWarning);
        statusCard.addView(progress, Ui.fill(this, 10));
        left.addView(statusCard, Ui.fill(this, 14));

        playButton = Ui.primary(this, "Play");
        playButton.setEnabled(false);
        playButton.setOnClickListener(v -> play());
        left.addView(playButton, Ui.fill(this, 12));
        left.addView(Ui.row(this, "Skip intro videos",
            "Starts at the title screen without the Microsoft Game Studios and Lionhead logos.",
            Ui.toggle(this, settings.skipIntros(), on -> settings.put("skip_intros", on))));
        cancelButton = Ui.secondary(this, "Cancel import");
        cancelButton.setVisibility(View.GONE);
        cancelButton.setOnClickListener(v -> { cancelImport = true; cancelButton.setEnabled(false); });
        left.addView(cancelButton, Ui.fill(this, 10));
        LinearLayout imports = new LinearLayout(this);
        imports.setOrientation(LinearLayout.HORIZONTAL);
        isoButton = Ui.secondary(this, "Select game ISO");
        isoButton.setOnClickListener(v -> pick(PICK_ISO));
        zipButton = Ui.secondary(this, "Import ZIP");
        zipButton.setOnClickListener(v -> pick(PICK_ZIP));
        LinearLayout.LayoutParams half = new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1);
        imports.addView(isoButton, half);
        LinearLayout.LayoutParams half2 = new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1);
        half2.leftMargin = Ui.dp(this, 10);
        imports.addView(zipButton, half2);
        left.addView(imports, Ui.fill(this, 10));
        Button drivers = Ui.secondary(this, "GPU drivers / downloads");
        drivers.setOnClickListener(v -> startActivity(new Intent(this, DriverActivity.class)));
        left.addView(drivers, Ui.fill(this, 10));

        ScrollView leftScroll = new ScrollView(this);
        leftScroll.addView(left);
        screen.addView(leftScroll, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.MATCH_PARENT, 0.9f));

        // Right: welcome (no game yet) or settings.
        ScrollView rightScroll = new ScrollView(this);
        rightScroll.setPadding(Ui.dp(this, 28), 0, 0, 0);
        LinearLayout right = new LinearLayout(this);
        right.setOrientation(LinearLayout.VERTICAL);
        welcome = buildWelcome();
        settingsColumn = buildSettings();
        right.addView(welcome);
        right.addView(settingsColumn);
        rightScroll.addView(right);
        screen.addView(rightScroll, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.MATCH_PARENT, 1.4f));
        setContentView(screen);
    }

    private LinearLayout buildWelcome() {
        LinearLayout c = Ui.card(this);
        c.addView(Ui.title(this, "Welcome"));
        c.addView(Ui.text(this, "To play, you need your own copy of Fable II for Xbox 360 "
            + "(Game of the Year edition: USA/Europe, German, French, Italian, Russian or Spanish).", 15, Ui.IVORY, false));
        TextView steps = Ui.text(this, "\n1.  Make a disc image (.iso) of your game and copy it to this device.\n"
            + "2.  Tap Select game ISO and choose the file.\n"
            + "3.  Wait for the files to be installed (about 7 GB free space is needed), then tap Play.\n\n"
            + "The ISO itself is not modified. After installing you may delete it to free space.", 14, Ui.MUTED, false);
        c.addView(steps);
        return c;
    }

    private LinearLayout buildSettings() {
        LinearLayout column = new LinearLayout(this);
        column.setOrientation(LinearLayout.VERTICAL);

        LinearLayout graphics = Ui.card(this);
        graphics.addView(Ui.title(this, "Graphics"));
        GpuProfile.Mode[] modes = GpuProfile.Mode.values();
        graphics.addView(Ui.row(this, "Graphics profile",
            "Auto: settings tuned for your GPU and driver.\n"
                + "Compatibility: reference renderer settings for tracking down graphics glitches; ignores resolution scale, FXAA and fine foliage, and may be slower.",
            Ui.segmented(this, new String[] { "Auto", "Compatibility" }, settings.mode().ordinal(),
                i -> { settings.setMode(modes[i]); updateProfileLabel(); })));
        String cachedRenderer = GpuDetector.cachedRenderer();
        profileLabel = Ui.text(this, cachedRenderer != null
            ? "Profile in use: " + settings.profileId(cachedRenderer)
            : "Profile in use: Detecting GPU\u2026", 13, Ui.MUTED, false);
        graphics.addView(profileLabel);
        int scale = settings.resolutionScale();
        graphics.addView(Ui.row(this, "Resolution scale",
            "1x is the Xbox 360's native 1120×720. 2x and 3x render more pixels and need a much faster GPU.",
            Ui.segmented(this, new String[] { "1x", "2x", "3x" }, scale - 1, i -> settings.put("resolution_scale", i + 1))));
        graphics.addView(Ui.row(this, "Anti-aliasing (MSAA)",
            "Smoother edges at a large performance cost. Off is recommended on handhelds.",
            Ui.toggle(this, settings.msaa(), on -> settings.put("msaa", on))));
        graphics.addView(Ui.row(this, "Smooth edges (FXAA)",
            "Softens jagged edges and the blocky grass and foliage pattern for about 1% frame rate. Recommended with MSAA off.",
            Ui.toggle(this, settings.fxaa(), on -> settings.put("fxaa", on))));
        graphics.addView(Ui.row(this, "Fine foliage pattern",
            "With MSAA off, draws grass and leaf edges with a finer 4x4 pattern instead of the blocky 2x2 one. No measurable cost.",
            Ui.toggle(this, settings.fineFoliage(), on -> settings.put("fine_foliage", on))));
        graphics.addView(Ui.row(this, "Triple buffering",
            "Allows one more queued frame. May add input latency; leave off unless it improves your experience.",
            Ui.toggle(this, settings.tripleBuffering(), on -> settings.put("triple_buffering", on))));
        graphics.addView(Ui.row(this, "Low latency mode",
            "Stops the game queuing frames ahead of the GPU: about 15 ms less input lag. With the current renderer it costs no measurable frame rate. Recommended.",
            Ui.toggle(this, settings.lowLatency(), on -> settings.put("low_latency", on))));
        // Only shown while a tester's fable_2.overrides.toml exists.
        overridesBox = new LinearLayout(this);
        overridesBox.setOrientation(LinearLayout.VERTICAL);
        overridesBox.addView(Ui.text(this, "Tester overrides (" + ConfigOverrides.FILE_NAME + ")", 16, Ui.WARN, true));
        overridesText = Ui.text(this, "", 13, Ui.MUTED, false);
        overridesText.setPadding(0, Ui.dp(this, 2), 0, 0);
        overridesBox.addView(overridesText);
        LinearLayout overrideButtons = new LinearLayout(this);
        Button clearOverrides = Ui.secondary(this, "Clear overrides");
        clearOverrides.setOnClickListener(v -> LauncherIo.executor().execute(() -> {
            File r = root();
            boolean cleared = r != null && Settings.clearOverrides(r);
            String summary = r == null ? null : settings.overridesSummary(r);
            runOnUiThread(() -> {
                if (isFinishing() || isDestroyed()) return;
                toast(cleared
                    ? "Overrides cleared. The original values come back the next time you tap Play."
                    : "Could not delete " + ConfigOverrides.FILE_NAME);
                applyOverrides(summary);
                playButton.requestFocus();
            });
        }));
        overrideButtons.addView(clearOverrides);
        overridesBox.addView(overrideButtons, Ui.fill(this, 8));
        overridesBox.setVisibility(View.GONE);
        graphics.addView(overridesBox, Ui.fill(this, 8));
        column.addView(graphics);

        LinearLayout controls = Ui.card(this);
        controls.addView(Ui.title(this, "Controls"));
        controls.addView(Ui.row(this, "Touch controls",
            "Auto shows them only when no gamepad is connected.",
            Ui.segmented(this, new String[] { "Auto", "On", "Off" }, settings.touchMode(), i -> settings.put("touch_mode", i))));
        controls.addView(Ui.row(this, "Touch opacity", null,
            Ui.slider(this, 100, Math.round(settings.touchOpacity() * 100), v -> settings.put("touch_opacity", Math.max(0.1f, v / 100f)))));
        controls.addView(Ui.row(this, "Touch button size", null,
            Ui.slider(this, 100, Math.round((settings.touchScale() - 0.6f) / 1.0f * 100),
                v -> settings.put("touch_scale", 0.6f + v / 100f))));
        controls.addView(Ui.row(this, "Vibrate on touch", null,
            Ui.toggle(this, settings.vibration(), on -> settings.put("touch_vibration", on))));
        LinearLayout controlButtons = new LinearLayout(this);
        Button layout = Ui.secondary(this, "Edit touch layout");
        layout.setOnClickListener(v -> startActivity(new Intent(this, TouchLayoutActivity.class)));
        Button remap = Ui.secondary(this, "Remap controller buttons");
        remap.setOnClickListener(v -> startActivity(new Intent(this, RemapActivity.class)));
        controlButtons.addView(layout);
        LinearLayout.LayoutParams gap = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT,
            LinearLayout.LayoutParams.WRAP_CONTENT);
        gap.leftMargin = Ui.dp(this, 10);
        controlButtons.addView(remap, gap);
        controls.addView(controlButtons, Ui.fill(this, 6));
        column.addView(controls, Ui.fill(this, 16));

        LinearLayout data = Ui.card(this);
        data.addView(Ui.title(this, "Saves and files"));
        data.addView(Ui.text(this, "Saves, settings and logs are in Android/data/org.fable2.recomp/files on "
            + "internal storage. Reinstalling the game files never touches your saves; uninstalling the app deletes them, "
            + "so export a backup first.", 13, Ui.MUTED, false));
        LinearLayout dataButtons = new LinearLayout(this);
        Button export = Ui.secondary(this, "Back up saves");
        export.setOnClickListener(v -> {
            Intent intent = new Intent(Intent.ACTION_CREATE_DOCUMENT);
            intent.addCategory(Intent.CATEGORY_OPENABLE);
            intent.setType("application/zip");
            intent.putExtra(Intent.EXTRA_TITLE, "fable2-saves.zip");
            startActivityForResult(intent, EXPORT_SAVES);
        });
        Button shareDiag = Ui.secondary(this, "Share diagnostics");
        shareDiag.setOnClickListener(v -> {
            Intent intent = new Intent(Intent.ACTION_CREATE_DOCUMENT);
            intent.addCategory(Intent.CATEGORY_OPENABLE);
            intent.setType("application/zip");
            intent.putExtra(Intent.EXTRA_TITLE, "fable2-diagnostics.zip");
            startActivityForResult(intent, EXPORT_DIAGNOSTICS);
        });
        dataButtons.addView(export);
        LinearLayout.LayoutParams diagGap = new LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        diagGap.leftMargin = Ui.dp(this, 10);
        dataButtons.addView(shareDiag, diagGap);
        data.addView(dataButtons, Ui.fill(this, 10));
        column.addView(data, Ui.fill(this, 16));

        LinearLayout about = Ui.card(this);
        about.addView(Ui.title(this, "About"));
        about.addView(Ui.text(this, "Version " + BuildConfig.VERSION_NAME + ". An unofficial fan project, not affiliated "
            + "with or endorsed by Microsoft or Lionhead Studios. No game content is included: you must own the game. "
            + "Built on the ReXGlue SDK, SDL3 and Mesa Turnip.", 13, Ui.MUTED, false));
        column.addView(about, Ui.fill(this, 16));
        return column;
    }

    private static boolean gameReady(File r) {
        return r != null && new File(r, "default.xex").isFile() && new File(r, "data").isDirectory()
            && new File(r, ".import-complete").isFile();
    }

    private void updateProfileLabel() {
        GpuDetector.rendererAsync(LauncherIo.executor(), renderer -> runOnUiThread(() -> {
            if (isFinishing() || isDestroyed()) return;
            profileLabel.setText("Profile in use: " + settings.profileId(renderer));
        }));
    }

    private void applyOverrides(String summary) {
        overridesBox.setVisibility(summary == null ? View.GONE : View.VISIBLE);
        if (summary != null) overridesText.setText(summary);
    }

    private static final class RefreshSnapshot {
        final String profileId;
        final String overridesSummary;
        final String diagnosticWarning;
        final boolean ready;
        final String xexHash;

        RefreshSnapshot(String profileId, String overridesSummary, String diagnosticWarning,
                boolean ready, String xexHash) {
            this.profileId = profileId;
            this.overridesSummary = overridesSummary;
            this.diagnosticWarning = diagnosticWarning;
            this.ready = ready;
            this.xexHash = xexHash;
        }
    }

    private void refresh() {
        // The driver can change in DriverActivity and testers push overrides with adb, so both update on resume.
        final long gen = refreshGeneration.incrementAndGet();
        LauncherIo.executor().execute(() -> {
            File r = root();
            String renderer = GpuDetector.renderer();
            String profileId = settings.profileId(renderer);
            String overridesSummary = r == null ? null : settings.overridesSummary(r);
            String warning = computeDiagnosticsWarning(r);
            boolean ready = gameReady(r);
            String hash = getSharedPreferences(Settings.PREFS, MODE_PRIVATE).getString("xex_hash", "");
            RefreshSnapshot snapshot = new RefreshSnapshot(profileId, overridesSummary, warning, ready, hash);
            runOnUiThread(() -> applyRefresh(gen, snapshot));
        });
    }

    private void applyRefresh(long gen, RefreshSnapshot snapshot) {
        if (isFinishing() || isDestroyed() || gen != refreshGeneration.get() || importing) return;
        lastKnownReady = snapshot.ready;
        profileLabel.setText("Profile in use: " + snapshot.profileId);
        applyOverrides(snapshot.overridesSummary);
        diagnosticWarning.setVisibility(snapshot.diagnosticWarning == null ? View.GONE : View.VISIBLE);
        if (snapshot.diagnosticWarning != null) diagnosticWarning.setText(snapshot.diagnosticWarning);
        boolean ready = snapshot.ready;
        playButton.setEnabled(ready && !launching);
        welcome.setVisibility(ready ? View.GONE : View.VISIBLE);
        isoButton.setText(ready ? "Reinstall ISO" : "Select game ISO");
        status.setText(ready ? "Game installed and ready." : "Game not installed yet.");
        status.setTextColor(ready ? Ui.GOOD : Ui.IVORY);
        String hash = snapshot.xexHash;
        if (ready && hash.isEmpty() && !hashing) {
            // Installed by an older build: identify it once in the background.
            hashing = true;
            version.setText("Checking game version\u2026");
            new Thread(() -> {
                try {
                    String h = sha256(new File(root(), "default.xex"));
                    getSharedPreferences(Settings.PREFS, MODE_PRIVATE).edit().putString("xex_hash", h).apply();
                } catch (Exception ignored) {}
                runOnUiThread(() -> {
                    hashing = false;
                    if (!isFinishing() && !isDestroyed() && !importing) refresh();
                });
            }, "XexHash").start();
            playButton.requestFocus();
            return;
        }
        GameVersions.Version v = ready ? GameVersions.find(hash) : null;
        if (!ready) version.setText("Select your Fable II disc image to begin.");
        else if (v == null) { version.setText("Unrecognised game executable (ID " + hash.substring(0, Math.min(12, hash.length())) + "). It may not start; please include this ID when reporting."); version.setTextColor(Ui.WARN); }
        else if (!v.supported) { version.setText(v.name + ": " + v.message); version.setTextColor(Ui.BAD); }
        else { version.setText("Detected: Fable II " + v.name); version.setTextColor(Ui.MUTED); }
        if (ready) playButton.requestFocus(); else isoButton.requestFocus();
    }

    private void play() {
        if (launching) return;
        launching = true;
        playButton.setEnabled(false);
        LauncherIo.executor().execute(() -> {
            IOException writeError = null;
            try {
                settings.writeGameConfig(root());
            } catch (IOException error) {
                writeError = error;
            }
            final IOException error = writeError;
            runOnUiThread(() -> {
                launching = false;
                if (isFinishing() || isDestroyed()) return;
                playButton.setEnabled(lastKnownReady && !importing);
                if (error != null) {
                    toast("Could not save settings: " + error.getMessage());
                    return;
                }
                getSharedPreferences(Settings.PREFS, MODE_PRIVATE).edit()
                    .putLong(PREF_LAST_LAUNCH_TS, System.currentTimeMillis()).apply();
                startActivity(new Intent(this, GameActivity.class));
            });
        });
    }

    private void pick(int request) {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        startActivityForResult(intent, request);
    }

    private void toast(String s) { Toast.makeText(this, s, Toast.LENGTH_LONG).show(); }

    @Override protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (result != RESULT_OK || data == null || data.getData() == null) return;
        Uri uri = data.getData();
        if (request == EXPORT_SAVES) { exportSaves(uri); return; }
        if (request == EXPORT_DIAGNOSTICS) { exportDiagnostics(uri); return; }
        if (request == PICK_ISO || request == PICK_ZIP) startImport(uri, request == PICK_ISO);
    }

    private void setImporting(boolean on) {
        importing = on;
        cancelImport = false;
        isoButton.setEnabled(!on); zipButton.setEnabled(!on); playButton.setEnabled(!on && lastKnownReady && !launching);
        cancelButton.setEnabled(true);
        cancelButton.setVisibility(on ? View.VISIBLE : View.GONE);
        progress.setVisibility(on ? View.VISIBLE : View.GONE);
        if (on) getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        else getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        if (on) cancelButton.requestFocus();
    }

    private void showProgress(String text, long done, long total) {
        runOnUiThread(() -> {
            status.setText(text);
            status.setTextColor(Ui.IVORY);
            version.setText(total > 0 ? (done >> 20) + " / " + (total >> 20) + " MiB" : (done >> 20) + " MiB");
            version.setTextColor(Ui.MUTED);
            progress.setIndeterminate(total <= 0);
            if (total > 0) progress.setProgress((int) (done * 1000 / total));
        });
    }

    private void startImport(Uri uri, boolean iso) {
        setImporting(true);
        showProgress("Preparing…", 0, 0);
        new Thread(() -> {
            String error = null;
            try {
                File target = root();
                if (target == null) throw new IOException("App storage is unavailable");
                new File(target, ".import-complete").delete();
                if (iso) importIso(uri, target); else importZip(uri, target);
                if (!new File(target, "default.xex").isFile() || !new File(target, "data").isDirectory())
                    throw new IOException("The game files were not found (default.xex and data/)");
                showProgress("Verifying game executable…", 0, 0);
                String hash = sha256(new File(target, "default.xex"));
                getSharedPreferences(Settings.PREFS, MODE_PRIVATE).edit().putString("xex_hash", hash).apply();
                if (!new File(target, ".import-complete").createNewFile()) throw new IOException("Cannot mark import complete");
            } catch (InterruptedIOException cancelled) {
                error = "Import cancelled. Select the ISO again to install.";
            } catch (Exception e) {
                error = "Import failed: " + e.getMessage();
            }
            final String message = error;
            runOnUiThread(() -> {
                setImporting(false);
                refresh();
                if (message != null) { status.setText(message); status.setTextColor(Ui.BAD); }
            });
        }, "GameImport").start();
    }

    /** Removes previously installed game files (never saves or settings). */
    private static void removeGameFiles(File target) throws IOException {
        for (String name : new String[] { "default.xex", "data", "nxeart" }) deleteTree(new File(target, name));
        // Older ZIP imports could include the unused system update; remove it if allowed.
        try { deleteTree(new File(target, "$SystemUpdate")); } catch (IOException ignored) {}
    }

    private static void deleteTree(File f) throws IOException {
        File[] children = f.isDirectory() ? f.listFiles() : null;
        if (children != null) for (File c : children) deleteTree(c);
        if (f.exists() && !f.delete()) throw new IOException("Cannot delete " + f.getName());
    }

    private void importIso(Uri uri, File target) throws IOException {
        try (ParcelFileDescriptor pfd = getContentResolver().openFileDescriptor(uri, "r");
             FileInputStream stream = new FileInputStream(pfd.getFileDescriptor());
             FileChannel channel = stream.getChannel()) {
            XisoReader reader;
            try { reader = new XisoReader(channel); }
            catch (IOException e) {
                throw new IOException(e.getMessage() + ". If the ISO is on cloud or network storage, copy it to the device first");
            }
            List<XisoReader.Entry> entries = reader.list();
            long total = 0;
            for (XisoReader.Entry e : entries) if (!skipped(e.path)) total += e.size;
            boolean hasXex = false;
            for (XisoReader.Entry e : entries) hasXex |= e.path.equalsIgnoreCase("default.xex");
            if (!hasXex) throw new IOException("This disc image has no default.xex; it is not a game disc");
            long existing = sizeOf(new File(target, "data")) + sizeOf(new File(target, "default.xex"));
            long free = new StatFs(target.getPath()).getAvailableBytes();
            if (free + existing < total + (256L << 20))
                throw new IOException("Not enough free space: " + ((total + (256L << 20)) >> 20) + " MiB needed, "
                    + ((free + existing) >> 20) + " MiB available");
            showProgress("Removing old game files…", 0, 0);
            removeGameFiles(target);
            String prefix = target.getCanonicalPath() + File.separator;
            byte[] buffer = new byte[4 << 20];
            long[] done = { 0 };
            long[] lastUpdate = { 0 };
            final long totalBytes = total;
            for (XisoReader.Entry e : entries) {
                if (skipped(e.path)) continue;
                if (cancelImport) throw new InterruptedIOException();
                File out = new File(target, e.path);
                if (!out.getCanonicalPath().startsWith(prefix)) throw new IOException("Invalid path on disc");
                if (e.directory) {
                    if (!out.isDirectory() && !out.mkdirs()) throw new IOException("Cannot create " + e.path);
                    continue;
                }
                File parent = out.getParentFile();
                if (!parent.isDirectory() && !parent.mkdirs()) throw new IOException("Cannot create " + e.path);
                File partial = new File(parent, out.getName() + ".importing");
                final String path = e.path;
                long before = done[0];
                try {
                    reader.extract(e, partial, buffer, () -> {
                        if (cancelImport) throw new RuntimeException(new InterruptedIOException());
                        long now = System.nanoTime();
                        if (now - lastUpdate[0] > 200_000_000L) {
                            lastUpdate[0] = now;
                            showProgress("Installing " + path, before, totalBytes);
                        }
                    });
                } catch (RuntimeException wrapped) {
                    partial.delete();
                    if (wrapped.getCause() instanceof InterruptedIOException) throw (InterruptedIOException) wrapped.getCause();
                    throw wrapped;
                } catch (IOException failure) { partial.delete(); throw failure; }
                if (!partial.renameTo(out)) { partial.delete(); throw new IOException("Cannot save " + e.path); }
                done[0] += e.size;
                showProgress("Installing game files…", done[0], totalBytes);
            }
        }
    }

    // The system update partition is useless to the recompilation.
    private static boolean skipped(String path) { return path.startsWith("$SystemUpdate"); }

    private static long sizeOf(File f) {
        if (f.isFile()) return f.length();
        long total = 0;
        File[] children = f.listFiles();
        if (children != null) for (File c : children) total += sizeOf(c);
        return total;
    }

    private void importZip(Uri uri, File target) throws IOException {
        String prefix = target.getCanonicalPath() + File.separator;
        long total = 0, lastUpdate = 0;
        long size = -1;
        try (ParcelFileDescriptor pfd = getContentResolver().openFileDescriptor(uri, "r")) { size = pfd.getStatSize(); }
        catch (Exception ignored) {}
        boolean cleared = false;
        try (InputStream source = getContentResolver().openInputStream(uri);
             ZipInputStream zip = new ZipInputStream(new BufferedInputStream(source, 1 << 20))) {
            byte[] buffer = new byte[1 << 20];
            ZipEntry entry;
            while ((entry = zip.getNextEntry()) != null) {
                if (cancelImport) throw new InterruptedIOException();
                String name = entry.getName().replace('\\', '/');
                // Only game content can be imported; preserve saves and settings.
                if (!(name.equals("default.xex") || name.startsWith("data/")
                    || name.equals("nxeart") || name.startsWith("nxeart/"))) continue;
                if (!cleared) { removeGameFiles(target); cleared = true; }
                File out = new File(target, name);
                if (!out.getCanonicalPath().startsWith(prefix)) throw new IOException("Invalid archive path");
                if (entry.isDirectory()) {
                    if (!out.isDirectory() && !out.mkdirs()) throw new IOException("Cannot create directory");
                    continue;
                }
                File parent = out.getParentFile();
                if (!parent.isDirectory() && !parent.mkdirs()) throw new IOException("Cannot create directory");
                File partial = new File(parent, out.getName() + ".importing");
                try (OutputStream dest = new BufferedOutputStream(new FileOutputStream(partial))) {
                    int count;
                    while ((count = zip.read(buffer)) != -1) {
                        if (cancelImport) throw new InterruptedIOException();
                        dest.write(buffer, 0, count); total += count;
                        if (total - lastUpdate > (32 << 20)) {
                            lastUpdate = total;
                            // Compressed size is unknown per entry; show uncompressed progress.
                            showProgress("Installing " + name, total, size > 0 ? Math.max(size, total) : 0);
                        }
                    }
                } catch (IOException error) { partial.delete(); throw error; }
                if (!partial.renameTo(out)) { partial.delete(); throw new IOException("Cannot save " + name); }
                zip.closeEntry();
            }
        }
        if (!cleared) throw new IOException("ZIP must contain default.xex and data/ at its root");
    }

    private static String sha256(File f) throws Exception {
        MessageDigest digest = MessageDigest.getInstance("SHA-256");
        try (InputStream in = new FileInputStream(f)) {
            byte[] buffer = new byte[1 << 20];
            for (int n; (n = in.read(buffer)) > 0; ) digest.update(buffer, 0, n);
        }
        StringBuilder s = new StringBuilder();
        for (byte b : digest.digest()) s.append(String.format("%02x", b));
        return s.toString();
    }

    private String computeDiagnosticsWarning(File r) {
        GpuReport report = r != null ? readGpuReport(new File(r, GpuReport.FILE_NAME)) : null;
        String warning = report != null ? report.failureSummary() : null;
        if (warning == null) {
            long lastLaunch = getSharedPreferences(Settings.PREFS, MODE_PRIVATE).getLong(PREF_LAST_LAUNCH_TS, 0L);
            GpuReport.ExitDiagnostic exit = readLatestAbnormalExit(lastLaunch, false);
            if (exit != null) warning = exit.launcherSummary();
        }
        return warning;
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

    private GpuReport.ExitDiagnostic readLatestAbnormalExit(long minTimestampMs, boolean includeTrace) {
        try {
            ActivityManager am = (ActivityManager) getSystemService(ACTIVITY_SERVICE);
            if (am == null) return null;
            List<ApplicationExitInfo> exits = am.getHistoricalProcessExitReasons(getPackageName(), 0, 5);
            if (exits == null) return null;
            for (ApplicationExitInfo info : exits) {
                if (minTimestampMs > 0L && info.getTimestamp() + 1000L < minTimestampMs) continue;
                if (!GpuReport.isAbnormalExitReason(info.getReason())) continue;
                String trace = "";
                boolean truncated = false;
                if (includeTrace) {
                    try (InputStream in = info.getTraceInputStream()) {
                        GpuReport.BoundedRead br = GpuReport.readBounded(in, GpuReport.MAX_TRACE_BYTES);
                        trace = br.text;
                        truncated = br.truncated;
                    } catch (Exception ignored) {}
                }
                return new GpuReport.ExitDiagnostic(
                    info.getReason(), info.getStatus(), info.getTimestamp(),
                    info.getDescription(), trace, truncated);
            }
        } catch (Exception ignored) {}
        return null;
    }

    private void exportDiagnostics(Uri uri) {
        new Thread(() -> {
            String message;
            try (OutputStream raw = getContentResolver().openOutputStream(uri);
                 ZipOutputStream zip = new ZipOutputStream(new BufferedOutputStream(raw))) {
                File base = root();
                int[] count = { 0 };
                for (File f : GpuReport.collectDiagnosticFiles(base)) {
                    addToZip(zip, base, f, count);
                }
                GpuReport.ExitDiagnostic exit = readLatestAbnormalExit(0L, true);
                String exitText = exit != null
                    ? exit.formatReportFile()
                    : "No abnormal process exits recorded.\n";
                zip.putNextEntry(new ZipEntry(GpuReport.EXIT_INFO_FILE));
                zip.write(exitText.getBytes(java.nio.charset.StandardCharsets.UTF_8));
                zip.closeEntry();
                ++count[0];
                message = "Exported " + count[0] + " diagnostic files.";
            } catch (Exception e) { message = "Diagnostics export failed: " + e.getMessage(); }
            final String m = message;
            runOnUiThread(() -> toast(m));
        }, "DiagnosticsExport").start();
    }

    private void exportSaves(Uri uri) {
        new Thread(() -> {
            String message;
            try (OutputStream raw = getContentResolver().openOutputStream(uri);
                 ZipOutputStream zip = new ZipOutputStream(new BufferedOutputStream(raw))) {
                File base = root();
                int[] count = { 0 };
                for (String name : new String[] { "saves", "fable_2.toml", "fable2_config.toml" })
                    addToZip(zip, base, new File(base, name), count);
                message = "Backed up " + count[0] + " files.";
            } catch (Exception e) { message = "Backup failed: " + e.getMessage(); }
            final String m = message;
            runOnUiThread(() -> toast(m));
        }, "SaveExport").start();
    }

    private static void addToZip(ZipOutputStream zip, File base, File f, int[] count) throws IOException {
        if (f.isDirectory()) {
            File[] children = f.listFiles();
            if (children != null) for (File c : children) addToZip(zip, base, c, count);
            return;
        }
        if (!f.isFile()) return;
        String name = base.toURI().relativize(f.toURI()).getPath();
        zip.putNextEntry(new ZipEntry(name));
        try (InputStream in = new FileInputStream(f)) {
            byte[] buffer = new byte[1 << 16];
            for (int n; (n = in.read(buffer)) > 0; ) zip.write(buffer, 0, n);
        }
        zip.closeEntry();
        ++count[0];
    }
}
