// SPDX-License-Identifier: GPL-2.0-or-later
package it.gssoft.lumenemu.spike;

import android.app.Activity;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.res.ColorStateList;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Bundle;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.text.TextUtils;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.animation.DecelerateInterpolator;
import android.widget.FrameLayout;
import android.widget.HorizontalScrollView;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Switch;
import android.widget.TextView;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;

/**
 * Home screen, console style: the selected game's art fills the background, its name and a Play
 * button sit on the left, and the library is a shelf of icons along the bottom. Settings open in
 * a panel that slides in from the right.
 */
public final class LibraryActivity extends Activity {
    private static final String PREFS = "library";
    private static final String KEY_ROOTS = "roots";
    private static final String KEY_DEFAULT_RENDER = "defaultRender";
    private static final String KEY_LAST = "lastGame";
    private static final String DEFAULT_ROOT = "/sdcard/ps4-midrange";
    /** Render heights offered: 0 draws targets at the game's own size. */
    private static final int[] RENDER_HEIGHTS = {0, 720, 540, 480, 360};
    private static final int FALLBACK_RENDER = 480;

    private static final int INK = 0xFF0A0D14;
    private static final int PANEL = 0xF2121824;
    private static final int SILVER = 0xFFD5DBE3;
    private static final int SILVER_DARK = 0xFF8E99A8;
    private static final int TEXT = 0xFFF4F6F9;
    private static final int DIM = 0xFF9AA4B2;
    private static final int GLASS = 0x22FFFFFF;
    private static final int GLASS_STRONG = 0x38FFFFFF;
    private static final int WARN = 0xFFF0B060;

    private final Handler handler = new Handler(Looper.getMainLooper());
    private final List<GameLibrary.Game> games = new ArrayList<>();
    private final Map<String, Bitmap> icons = new HashMap<>();
    private final Map<String, Bitmap> art = new HashMap<>();
    private int selected = -1;
    private int scanGeneration;

    private ImageView backgroundA;
    private ImageView backgroundB;
    private boolean showingA = true;
    private TextView banner;
    private TextView heroTitle;
    private LinearLayout heroChips;
    private TextView heroHint;
    private FrameLayout playButton;
    private TextView playLabel;
    private ImageView playIcon;
    private FrameLayout settingsButton;
    private TextView shelfLabel;
    private LinearLayout shelf;
    private HorizontalScrollView shelfScroll;
    private FrameLayout panelLayer;
    private LinearLayout panel;
    private Runnable panelBack;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        getWindow().setStatusBarColor(INK);
        getWindow().setNavigationBarColor(INK);

        FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(INK);
        backgroundA = backgroundImage();
        backgroundB = backgroundImage();
        root.addView(backgroundA, match());
        root.addView(backgroundB, match());
        View shadeSide = new View(this);
        shadeSide.setBackground(new GradientDrawable(GradientDrawable.Orientation.LEFT_RIGHT,
                new int[] {0xF20A0D14, 0xB30A0D14, 0x330A0D14}));
        root.addView(shadeSide, match());
        View shadeBottom = new View(this);
        shadeBottom.setBackground(new GradientDrawable(GradientDrawable.Orientation.BOTTOM_TOP,
                new int[] {0xFF0A0D14, 0xCC0A0D14, 0x000A0D14}));
        FrameLayout.LayoutParams bottomParams = new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(260), Gravity.BOTTOM);
        root.addView(shadeBottom, bottomParams);

        LinearLayout content = new LinearLayout(this);
        content.setOrientation(LinearLayout.VERTICAL);
        content.setPadding(dp(32), dp(14), dp(32), dp(6));
        root.addView(content, match());

        content.addView(topBar());

        banner = text("", 13, WARN, false);
        banner.setPadding(dp(14), dp(10), dp(14), dp(10));
        banner.setBackground(rounded(0x33F0B060, dp(10)));
        banner.setMaxLines(4);
        banner.setEllipsize(TextUtils.TruncateAt.END);
        banner.setVisibility(View.GONE);
        banner.setOnClickListener(view -> banner.setVisibility(View.GONE));
        LinearLayout.LayoutParams bannerParams = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        bannerParams.topMargin = dp(12);
        content.addView(banner, bannerParams);

        content.addView(new View(this), new LinearLayout.LayoutParams(0, 0, 1));
        content.addView(hero());
        content.addView(new View(this), new LinearLayout.LayoutParams(0, 0, 1));

        shelfLabel = text("LIBRARY", 11, DIM, true);
        shelfLabel.setLetterSpacing(0.22f);
        content.addView(shelfLabel);
        shelf = new LinearLayout(this);
        shelf.setOrientation(LinearLayout.HORIZONTAL);
        shelf.setGravity(Gravity.CENTER_VERTICAL);
        shelf.setPadding(dp(8), dp(12), dp(8), dp(12));
        shelf.setClipChildren(false);
        shelf.setClipToPadding(false);
        shelfScroll = new HorizontalScrollView(this);
        shelfScroll.setHorizontalScrollBarEnabled(false);
        shelfScroll.setClipChildren(false);
        shelfScroll.setClipToPadding(false);
        shelfScroll.addView(shelf);
        content.addView(shelfScroll, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        panelLayer = new FrameLayout(this);
        panelLayer.setBackgroundColor(0x99000000);
        panelLayer.setVisibility(View.GONE);
        panelLayer.setOnClickListener(view -> closePanel());
        panel = new LinearLayout(this);
        panel.setOrientation(LinearLayout.VERTICAL);
        panel.setClickable(true);
        GradientDrawable panelShape = new GradientDrawable();
        panelShape.setColor(PANEL);
        panelShape.setCornerRadii(new float[] {dp(22), dp(22), 0, 0, 0, 0, dp(22), dp(22)});
        panel.setBackground(panelShape);
        panel.setPadding(dp(24), dp(22), dp(24), dp(18));
        panelLayer.addView(panel, new FrameLayout.LayoutParams(
                dp(420), ViewGroup.LayoutParams.MATCH_PARENT, Gravity.END));
        root.addView(panelLayer, match());

        setContentView(root);
        hideSystemBars();
    }

    @Override
    protected void onResume() {
        super.onResume();
        hideSystemBars();
        File failure = new File(getFilesDir(), RuntimeActivity.FAILURE_FILE);
        if (failure.isFile()) {
            String message;
            try {
                message = new String(Files.readAllBytes(failure.toPath()),
                        StandardCharsets.UTF_8).trim();
            } catch (IOException error) {
                message = "(record unreadable)";
            }
            showBanner("The last session stopped: " + message);
        }
        rescan();
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) {
            hideSystemBars();
        }
    }

    @Override
    public void onBackPressed() {
        if (panelLayer.getVisibility() == View.VISIBLE) {
            if (panelBack != null) {
                panelBack.run();
            } else {
                closePanel();
            }
            return;
        }
        super.onBackPressed();
    }

    @Override
    public boolean onKeyDown(int keyCode, KeyEvent event) {
        // Controller shortcuts: Start / Y open the game's settings.
        if (panelLayer.getVisibility() != View.VISIBLE && selected >= 0
                && (keyCode == KeyEvent.KEYCODE_BUTTON_START || keyCode == KeyEvent.KEYCODE_BUTTON_Y)) {
            showGameSettings(games.get(selected));
            return true;
        }
        return super.onKeyDown(keyCode, event);
    }

    private void hideSystemBars() {
        WindowInsetsController controller = getWindow().getInsetsController();
        if (controller != null) {
            controller.hide(WindowInsets.Type.systemBars());
            controller.setSystemBarsBehavior(
                    WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
        }
    }

    // ---- Layout pieces ----

    private View topBar() {
        LinearLayout bar = new LinearLayout(this);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        ImageView logo = new ImageView(this);
        logo.setImageResource(R.mipmap.ic_launcher);
        bar.addView(logo, new LinearLayout.LayoutParams(dp(40), dp(40)));
        LinearLayout names = new LinearLayout(this);
        names.setOrientation(LinearLayout.VERTICAL);
        names.setPadding(dp(12), 0, 0, 0);
        TextView name = text("SILVER HORN", 15, SILVER, true);
        name.setLetterSpacing(0.28f);
        names.addView(name);
        TextView by = text("by Taurus Silver", 11, DIM, false);
        by.setLetterSpacing(0.06f);
        names.addView(by);
        bar.addView(names, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        bar.addView(iconButton(R.drawable.ic_ui_refresh, "Refresh", view -> rescan()));
        bar.addView(iconButton(R.drawable.ic_ui_folder, "Library folders", view -> showFolders()));
        bar.addView(iconButton(R.drawable.ic_ui_tune, "Advanced launcher",
                view -> startActivity(new Intent(this, HostLauncherActivity.class))));
        return bar;
    }

    private View hero() {
        LinearLayout hero = new LinearLayout(this);
        hero.setOrientation(LinearLayout.VERTICAL);
        heroTitle = text("", 32, TEXT, true);
        heroTitle.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        heroTitle.setMaxLines(2);
        heroTitle.setEllipsize(TextUtils.TruncateAt.END);
        heroTitle.setShadowLayer(dp(8), 0, dp(2), 0x99000000);
        heroTitle.setMaxWidth(dp(560));
        hero.addView(heroTitle);
        heroChips = new LinearLayout(this);
        heroChips.setOrientation(LinearLayout.HORIZONTAL);
        heroChips.setPadding(0, dp(10), 0, 0);
        hero.addView(heroChips);
        heroHint = text("", 14, DIM, false);
        heroHint.setPadding(0, dp(10), 0, 0);
        heroHint.setMaxWidth(dp(560));
        hero.addView(heroHint);

        LinearLayout actions = new LinearLayout(this);
        actions.setOrientation(LinearLayout.HORIZONTAL);
        actions.setPadding(0, dp(16), 0, 0);
        playButton = pill(true);
        LinearLayout playRow = (LinearLayout) playButton.getChildAt(0);
        playIcon = (ImageView) playRow.getChildAt(0);
        playLabel = (TextView) playRow.getChildAt(1);
        playButton.setOnClickListener(view -> primaryAction());
        actions.addView(playButton);
        settingsButton = pill(false);
        LinearLayout settingsRow = (LinearLayout) settingsButton.getChildAt(0);
        ((ImageView) settingsRow.getChildAt(0)).setImageResource(R.drawable.ic_ui_tune);
        ((TextView) settingsRow.getChildAt(1)).setText("Game settings");
        settingsButton.setOnClickListener(view -> {
            if (selected >= 0) {
                showGameSettings(games.get(selected));
            }
        });
        LinearLayout.LayoutParams gap = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        gap.leftMargin = dp(12);
        actions.addView(settingsButton, gap);
        hero.addView(actions);
        return hero;
    }

    /** A rounded button: filled silver (primary) or glass outline. */
    private FrameLayout pill(boolean primary) {
        FrameLayout button = new FrameLayout(this);
        button.setFocusable(true);
        button.setClickable(true);
        GradientDrawable shape;
        if (primary) {
            shape = new GradientDrawable(GradientDrawable.Orientation.TOP_BOTTOM,
                    new int[] {0xFFFFFFFF, SILVER, 0xFFAEB8C5});
        } else {
            shape = new GradientDrawable();
            shape.setColor(GLASS);
            shape.setStroke(dp(1), 0x55FFFFFF);
        }
        shape.setCornerRadius(dp(28));
        button.setBackground(shape);
        button.setForeground(getDrawable(android.R.drawable.list_selector_background));
        button.setOnFocusChangeListener((view, focused) -> view.animate()
                .scaleX(focused ? 1.06f : 1f).scaleY(focused ? 1.06f : 1f).setDuration(120).start());
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(dp(primary ? 24 : 20), dp(11), dp(primary ? 28 : 22), dp(11));
        ImageView icon = new ImageView(this);
        icon.setImageResource(R.drawable.ic_ui_play);
        icon.setImageTintList(ColorStateList.valueOf(primary ? INK : TEXT));
        row.addView(icon, new LinearLayout.LayoutParams(dp(22), dp(22)));
        TextView label = text(primary ? "Play" : "", 16, primary ? INK : TEXT, true);
        label.setPadding(dp(10), 0, 0, 0);
        row.addView(label);
        button.addView(row);
        return button;
    }

    private View iconButton(int icon, String description, View.OnClickListener listener) {
        ImageView button = new ImageView(this);
        button.setImageResource(icon);
        button.setImageTintList(ColorStateList.valueOf(SILVER));
        button.setScaleType(ImageView.ScaleType.CENTER);
        button.setBackground(oval(GLASS));
        button.setForeground(getDrawable(android.R.drawable.list_selector_background));
        button.setContentDescription(description);
        button.setFocusable(true);
        button.setClickable(true);
        button.setOnClickListener(listener);
        LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(dp(46), dp(46));
        params.leftMargin = dp(10);
        button.setLayoutParams(params);
        return button;
    }

    private ImageView backgroundImage() {
        ImageView view = new ImageView(this);
        view.setScaleType(ImageView.ScaleType.CENTER_CROP);
        view.setAlpha(0f);
        return view;
    }

    // ---- Library ----

    private SharedPreferences prefs() {
        return getSharedPreferences(PREFS, MODE_PRIVATE);
    }

    private List<String> roots() {
        Set<String> saved = prefs().getStringSet(KEY_ROOTS, null);
        List<String> roots = new ArrayList<>();
        if (saved == null) {
            roots.add(DEFAULT_ROOT);
        } else {
            roots.addAll(saved);
            roots.sort(String::compareToIgnoreCase);
        }
        return roots;
    }

    private void saveRoots(List<String> roots) {
        prefs().edit().putStringSet(KEY_ROOTS, new LinkedHashSet<>(roots)).apply();
    }

    private void rescan() {
        if (!Environment.isExternalStorageManager()) {
            games.clear();
            rebuildShelf();
            select(-1);
            return;
        }
        int generation = ++scanGeneration;
        List<File> folders = new ArrayList<>();
        for (String root : roots()) {
            folders.add(new File(root));
        }
        new Thread(() -> {
            List<GameLibrary.Game> found = GameLibrary.scan(folders);
            Map<String, Bitmap> loadedIcons = new HashMap<>();
            Map<String, Bitmap> loadedArt = new HashMap<>();
            for (GameLibrary.Game game : found) {
                String key = game.root.getPath();
                Bitmap icon = icons.get(key);
                loadedIcons.put(key, icon != null ? icon : decode(game.icon, 256));
                Bitmap picture = art.get(key);
                loadedArt.put(key, picture != null ? picture : decode(game.art, 1280));
            }
            handler.post(() -> {
                if (generation != scanGeneration || isDestroyed()) {
                    return;
                }
                String previous = selected >= 0 && selected < games.size()
                        ? games.get(selected).root.getPath()
                        : prefs().getString(KEY_LAST, "");
                games.clear();
                games.addAll(found);
                icons.clear();
                icons.putAll(loadedIcons);
                art.clear();
                art.putAll(loadedArt);
                rebuildShelf();
                int index = games.isEmpty() ? -1 : 0;
                for (int i = 0; i < games.size(); i++) {
                    if (games.get(i).root.getPath().equals(previous)) {
                        index = i;
                    }
                }
                selected = -2; // force a refresh even when the index is unchanged
                select(index);
                if (index >= 0) {
                    shelf.getChildAt(index).requestFocus();
                } else {
                    playButton.requestFocus();
                }
            });
        }, "LibraryScan").start();
    }

    /** Decodes a PNG at no more than about maxWidth pixels wide. */
    private static Bitmap decode(File file, int maxWidth) {
        if (file == null) {
            return null;
        }
        BitmapFactory.Options bounds = new BitmapFactory.Options();
        bounds.inJustDecodeBounds = true;
        BitmapFactory.decodeFile(file.getPath(), bounds);
        BitmapFactory.Options options = new BitmapFactory.Options();
        options.inSampleSize = 1;
        while (bounds.outWidth / (options.inSampleSize * 2) >= maxWidth) {
            options.inSampleSize *= 2;
        }
        return BitmapFactory.decodeFile(file.getPath(), options);
    }

    private void rebuildShelf() {
        shelf.removeAllViews();
        for (int i = 0; i < games.size(); i++) {
            shelf.addView(tile(i));
        }
        shelfLabel.setText(games.isEmpty() ? "" : "LIBRARY  ·  " + games.size()
                + (games.size() == 1 ? " GAME" : " GAMES"));
    }

    private View tile(int index) {
        GameLibrary.Game game = games.get(index);
        FrameLayout tile = new FrameLayout(this);
        tile.setFocusable(true);
        tile.setClickable(true);
        tile.setPadding(dp(3), dp(3), dp(3), dp(3));
        ImageView image = new ImageView(this);
        image.setScaleType(ImageView.ScaleType.CENTER_CROP);
        image.setClipToOutline(true);
        image.setBackground(rounded(0xFF1E2636, dp(14)));
        Bitmap bitmap = icons.get(game.root.getPath());
        if (bitmap != null) {
            image.setImageBitmap(bitmap);
        } else {
            image.setImageResource(R.mipmap.ic_launcher);
        }
        tile.addView(image, match());
        LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(dp(84), dp(84));
        params.rightMargin = dp(18);
        tile.setLayoutParams(params);
        tile.setOnClickListener(view -> {
            if (selected == index) {
                play(game);
            } else {
                select(index);
            }
        });
        tile.setOnLongClickListener(view -> {
            select(index);
            showGameSettings(game);
            return true;
        });
        tile.setOnFocusChangeListener((view, focused) -> {
            if (focused) {
                select(index);
            }
        });
        return tile;
    }

    private void select(int index) {
        if (index == selected) {
            return;
        }
        selected = index;
        for (int i = 0; i < shelf.getChildCount(); i++) {
            View tile = shelf.getChildAt(i);
            boolean on = i == index;
            tile.animate().scaleX(on ? 1.12f : 0.94f).scaleY(on ? 1.12f : 0.94f)
                    .alpha(on ? 1f : 0.55f).setDuration(180)
                    .setInterpolator(new DecelerateInterpolator()).start();
            tile.setBackground(on ? ring() : null);
        }
        heroChips.removeAllViews();
        settingsButton.setVisibility(index >= 0 ? View.VISIBLE : View.GONE);
        if (index < 0) {
            showBackground(null);
            playIcon.setImageResource(R.drawable.ic_ui_folder);
            if (!Environment.isExternalStorageManager()) {
                heroTitle.setText("Welcome to Silver Horn");
                heroHint.setText("Allow access to your files so Silver Horn can find your game folders.");
                playLabel.setText("Allow file access");
            } else {
                heroTitle.setText("No games yet");
                heroHint.setText("Put each game folder (eboot.bin and sce_sys) in "
                        + TextUtils.join(", ", roots()) + ", or add the folder where you keep them.");
                playLabel.setText("Add a folder");
            }
            heroHint.setVisibility(View.VISIBLE);
            return;
        }
        GameLibrary.Game game = games.get(index);
        prefs().edit().putString(KEY_LAST, game.root.getPath()).apply();
        heroTitle.setText(game.title);
        heroHint.setVisibility(View.GONE);
        playIcon.setImageResource(R.drawable.ic_ui_play);
        playLabel.setText("Play");
        if (!game.titleId.isEmpty()) {
            heroChips.addView(chip(game.titleId));
        }
        if (!game.version.isEmpty()) {
            heroChips.addView(chip("v" + game.version));
        }
        heroChips.addView(chip(renderLabel(effectiveRender(game)) + " render"));
        showBackground(art.get(game.root.getPath()));
        View tile = shelf.getChildAt(index);
        if (tile != null) {
            shelfScroll.post(() -> shelfScroll.smoothScrollTo(
                    Math.max(0, tile.getLeft() - dp(40)), 0));
        }
    }

    /** Crossfades the background art. */
    private void showBackground(Bitmap bitmap) {
        ImageView next = showingA ? backgroundB : backgroundA;
        ImageView current = showingA ? backgroundA : backgroundB;
        showingA = !showingA;
        next.setImageBitmap(bitmap);
        next.animate().cancel();
        current.animate().cancel();
        next.animate().alpha(bitmap != null ? 1f : 0f).setDuration(350).start();
        current.animate().alpha(0f).setDuration(350).start();
        next.setScaleX(1.04f);
        next.setScaleY(1.04f);
        next.animate().scaleX(1f).scaleY(1f).setDuration(900).start();
    }

    private void primaryAction() {
        if (selected >= 0) {
            play(games.get(selected));
        } else if (!Environment.isExternalStorageManager()) {
            openAllFilesAccessSettings();
        } else {
            showBrowser(Environment.getExternalStorageDirectory());
        }
    }

    private void showBanner(String message) {
        banner.setText(message + "   ✕");
        banner.setVisibility(View.VISIBLE);
    }

    // ---- Per-game settings ----

    private SharedPreferences gamePrefs(GameLibrary.Game game) {
        return getSharedPreferences("game:" + game.key().replaceAll("[^A-Za-z0-9_.-]", "_"),
                MODE_PRIVATE);
    }

    private int defaultRender() {
        return prefs().getInt(KEY_DEFAULT_RENDER, FALLBACK_RENDER);
    }

    /** -1 means the library default. */
    private int renderSetting(GameLibrary.Game game) {
        return gamePrefs(game).getInt("render", -1);
    }

    private int effectiveRender(GameLibrary.Game game) {
        int value = renderSetting(game);
        return value < 0 ? defaultRender() : value;
    }

    private static String renderLabel(int height) {
        return height == 0 ? "Full" : height + "p";
    }

    private void play(GameLibrary.Game game) {
        SharedPreferences settings = gamePrefs(game);
        List<String> environment = new ArrayList<>();
        int render = effectiveRender(game);
        if (render > 0) {
            environment.add("LUMEN_RENDER_HEIGHT=" + render);
        }
        if (!settings.getBoolean("showFps", true)) {
            environment.add("SILVER_HORN_HIDE_FPS=1");
        }
        // The advanced screen's entries come last, so they override these.
        environment.addAll(HostLauncherActivity.savedEnvironment(this));
        String error = GameLauncher.launch(this, game.root, settings.getBoolean("ebootOnly", false),
                settings.getBoolean("fullHd", false), false, environment);
        if (error != null) {
            showBanner(error);
        }
    }

    private void showGameSettings(GameLibrary.Game game) {
        SharedPreferences settings = gamePrefs(game);
        LinearLayout body = openPanel(game.title, null);
        body.addView(note(game.root.getPath()));

        body.addView(section("RENDER RESOLUTION"));
        body.addView(note("Lower is faster. Games are drawn at this height, then shown full screen."));
        int[] choices = new int[RENDER_HEIGHTS.length + 1];
        String[] labels = new String[choices.length];
        choices[0] = -1;
        labels[0] = "Default · " + renderLabel(defaultRender());
        for (int i = 0; i < RENDER_HEIGHTS.length; i++) {
            choices[i + 1] = RENDER_HEIGHTS[i];
            labels[i + 1] = renderLabel(RENDER_HEIGHTS[i]);
        }
        body.addView(segments(labels, choices, renderSetting(game), value -> {
            settings.edit().putInt("render", value).apply();
            refreshChips();
        }));

        body.addView(section("OPTIONS"));
        body.addView(toggle("FPS counter", "Frames per second in the corner",
                settings.getBoolean("showFps", true),
                on -> settings.edit().putBoolean("showFps", on).apply()));
        body.addView(toggle("1080p output", "Off: 1280x720, lighter on the phone",
                settings.getBoolean("fullHd", false),
                on -> settings.edit().putBoolean("fullHd", on).apply()));
        body.addView(toggle("Only eboot.bin", "Ignore the game's own sce_module libraries",
                settings.getBoolean("ebootOnly", false),
                on -> settings.edit().putBoolean("ebootOnly", on).apply()));

        FrameLayout play = pill(true);
        play.setOnClickListener(view -> {
            closePanel();
            play(game);
        });
        LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        params.topMargin = dp(22);
        body.addView(play, params);
        play.requestFocus();
    }

    private void refreshChips() {
        int index = selected;
        selected = -2;
        select(index);
    }

    // ---- Library folders ----

    private void showFolders() {
        LinearLayout body = openPanel("Library", null);
        body.addView(section("GAME FOLDERS"));
        body.addView(note("Silver Horn looks for games in these folders and two levels inside them."));
        List<String> roots = roots();
        for (String root : roots) {
            boolean exists = new File(root).isDirectory();
            body.addView(row(R.drawable.ic_ui_folder, root, exists ? null : "Not found",
                    R.drawable.ic_ui_close, () -> {
                        roots.remove(root);
                        saveRoots(roots);
                        rescan();
                        showFolders();
                    }, null));
        }
        body.addView(row(R.drawable.ic_ui_folder, "Add a folder", null, 0, null,
                () -> showBrowser(Environment.getExternalStorageDirectory())));

        body.addView(section("DEFAULT RENDER RESOLUTION"));
        body.addView(note("Used by every game that has no setting of its own."));
        int[] values = RENDER_HEIGHTS.clone();
        String[] labels = new String[values.length];
        for (int i = 0; i < values.length; i++) {
            labels[i] = renderLabel(values[i]);
        }
        body.addView(segments(labels, values, defaultRender(), value -> {
            prefs().edit().putInt(KEY_DEFAULT_RENDER, value).apply();
            refreshChips();
        }));
    }

    /** Folder browser inside the panel. */
    private void showBrowser(File directory) {
        if (!Environment.isExternalStorageManager()) {
            openAllFilesAccessSettings();
            return;
        }
        File parent = directory.getParentFile();
        boolean canGoUp = parent != null && parent.canRead();
        LinearLayout body = openPanel("Add a folder", canGoUp ? () -> showBrowser(parent) : this::showFolders);
        body.addView(note(directory.getPath()));
        FrameLayout use = pill(true);
        LinearLayout useRow = (LinearLayout) use.getChildAt(0);
        ((ImageView) useRow.getChildAt(0)).setImageResource(R.drawable.ic_ui_folder);
        ((TextView) useRow.getChildAt(1)).setText("Use this folder");
        use.setOnClickListener(view -> {
            List<String> roots = roots();
            if (!roots.contains(directory.getPath())) {
                roots.add(directory.getPath());
                saveRoots(roots);
            }
            closePanel();
            rescan();
        });
        LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        params.topMargin = dp(10);
        params.bottomMargin = dp(10);
        body.addView(use, params);

        File[] children = directory.listFiles(File::isDirectory);
        List<File> folders = new ArrayList<>();
        if (children != null) {
            folders.addAll(Arrays.asList(children));
        }
        folders.removeIf(folder -> folder.getName().startsWith("."));
        folders.sort((a, b) -> a.getName().compareToIgnoreCase(b.getName()));
        if (canGoUp) {
            body.addView(row(R.drawable.ic_ui_back, "Up", null, 0, null, () -> showBrowser(parent)));
        }
        for (File folder : folders) {
            boolean game = GameLibrary.isGameFolder(folder);
            body.addView(row(R.drawable.ic_ui_folder, folder.getName(), game ? "Game" : null, 0, null,
                    () -> showBrowser(folder)));
        }
        if (folders.isEmpty()) {
            body.addView(note("No folders here."));
        }
    }

    private void openAllFilesAccessSettings() {
        Intent intent = new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                Uri.parse("package:" + getPackageName()));
        try {
            startActivity(intent);
        } catch (RuntimeException error) {
            startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
        }
    }

    // ---- Side panel ----

    /** Clears the panel, gives it a header, slides it in, and returns the scrolling body. */
    private LinearLayout openPanel(String title, Runnable back) {
        panelBack = back;
        panel.removeAllViews();
        LinearLayout header = new LinearLayout(this);
        header.setOrientation(LinearLayout.HORIZONTAL);
        header.setGravity(Gravity.CENTER_VERTICAL);
        if (back != null) {
            View backButton = iconButton(R.drawable.ic_ui_back, "Back", view -> back.run());
            ((LinearLayout.LayoutParams) backButton.getLayoutParams()).leftMargin = 0;
            ((LinearLayout.LayoutParams) backButton.getLayoutParams()).rightMargin = dp(12);
            header.addView(backButton);
        }
        TextView name = text(title, 22, TEXT, true);
        name.setMaxLines(2);
        name.setEllipsize(TextUtils.TruncateAt.END);
        header.addView(name, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        header.addView(iconButton(R.drawable.ic_ui_close, "Close", view -> closePanel()));
        panel.addView(header);

        ScrollView scroll = new ScrollView(this);
        scroll.setVerticalScrollBarEnabled(false);
        LinearLayout body = new LinearLayout(this);
        body.setOrientation(LinearLayout.VERTICAL);
        body.setPadding(0, dp(6), 0, dp(12));
        scroll.addView(body);
        panel.addView(scroll, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1));

        if (panelLayer.getVisibility() != View.VISIBLE) {
            panelLayer.setVisibility(View.VISIBLE);
            panelLayer.setAlpha(0f);
            panelLayer.animate().alpha(1f).setDuration(160).start();
            panel.setTranslationX(dp(420));
            panel.animate().translationX(0).setDuration(240)
                    .setInterpolator(new DecelerateInterpolator(2f)).start();
        }
        return body;
    }

    private void closePanel() {
        if (panelLayer.getVisibility() != View.VISIBLE) {
            return;
        }
        panelBack = null;
        panel.animate().translationX(dp(420)).setDuration(200).start();
        panelLayer.animate().alpha(0f).setDuration(200)
                .withEndAction(() -> {
                    panelLayer.setVisibility(View.GONE);
                    if (selected >= 0 && selected < shelf.getChildCount()) {
                        shelf.getChildAt(selected).requestFocus();
                    }
                }).start();
    }

    private interface IntChoice {
        void chosen(int value);
    }

    private interface Toggled {
        void changed(boolean on);
    }

    /** A row of chips where exactly one is on. */
    private View segments(String[] labels, int[] values, int current, IntChoice listener) {
        LinearLayout wrap = new LinearLayout(this);
        wrap.setOrientation(LinearLayout.VERTICAL);
        List<TextView> chips = new ArrayList<>();
        LinearLayout line = null;
        for (int i = 0; i < labels.length; i++) {
            if (i % 3 == 0) {
                line = new LinearLayout(this);
                line.setOrientation(LinearLayout.HORIZONTAL);
                line.setPadding(0, dp(4), 0, dp(4));
                wrap.addView(line);
            }
            TextView chip = text(labels[i], 14, TEXT, true);
            chip.setGravity(Gravity.CENTER);
            chip.setPadding(dp(8), dp(11), dp(8), dp(11));
            chip.setFocusable(true);
            chip.setClickable(true);
            chip.setMaxLines(1);
            chip.setEllipsize(TextUtils.TruncateAt.END);
            int value = values[i];
            chip.setTag(value);
            chip.setOnClickListener(view -> {
                for (TextView other : chips) {
                    styleSegment(other, other == view);
                }
                listener.chosen(value);
            });
            chips.add(chip);
            styleSegment(chip, value == current);
            LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(
                    0, ViewGroup.LayoutParams.WRAP_CONTENT, 1);
            params.rightMargin = dp(8);
            line.addView(chip, params);
        }
        // Keep the last line's chips the same width as the others.
        while (line != null && line.getChildCount() < 3) {
            LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(0, 0, 1);
            params.rightMargin = dp(8);
            line.addView(new View(this), params);
        }
        return wrap;
    }

    private void styleSegment(TextView chip, boolean on) {
        GradientDrawable shape = on
                ? new GradientDrawable(GradientDrawable.Orientation.TOP_BOTTOM,
                        new int[] {0xFFFFFFFF, SILVER})
                : new GradientDrawable();
        if (!on) {
            shape.setColor(GLASS);
        }
        shape.setCornerRadius(dp(12));
        chip.setBackground(shape);
        chip.setTextColor(on ? INK : TEXT);
    }

    private View toggle(String title, String detail, boolean checked, Toggled listener) {
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(dp(14), dp(10), dp(8), dp(10));
        row.setBackground(rounded(GLASS, dp(14)));
        LinearLayout texts = new LinearLayout(this);
        texts.setOrientation(LinearLayout.VERTICAL);
        texts.addView(text(title, 15, TEXT, true));
        texts.addView(text(detail, 12, DIM, false));
        row.addView(texts, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        Switch toggle = new Switch(this);
        toggle.setChecked(checked);
        toggle.setThumbTintList(new ColorStateList(
                new int[][] {{android.R.attr.state_checked}, {}}, new int[] {0xFFFFFFFF, SILVER_DARK}));
        toggle.setTrackTintList(new ColorStateList(
                new int[][] {{android.R.attr.state_checked}, {}}, new int[] {SILVER, 0x44FFFFFF}));
        toggle.setOnCheckedChangeListener((view, on) -> listener.changed(on));
        row.addView(toggle);
        row.setClickable(true);
        row.setOnClickListener(view -> toggle.toggle());
        LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        params.bottomMargin = dp(8);
        row.setLayoutParams(params);
        return row;
    }

    /** A tappable list row with an icon, a label, an optional tag and an optional end action. */
    private View row(int icon, String label, String tag, int endIcon, Runnable endAction, Runnable action) {
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(dp(14), dp(10), dp(8), dp(10));
        row.setBackground(rounded(GLASS, dp(14)));
        row.setForeground(getDrawable(android.R.drawable.list_selector_background));
        row.setMinimumHeight(dp(52));
        ImageView start = new ImageView(this);
        start.setImageResource(icon);
        start.setImageTintList(ColorStateList.valueOf(SILVER));
        row.addView(start, new LinearLayout.LayoutParams(dp(22), dp(22)));
        TextView name = text(label, 15, TEXT, false);
        name.setPadding(dp(12), 0, dp(8), 0);
        name.setMaxLines(2);
        name.setEllipsize(TextUtils.TruncateAt.MIDDLE);
        row.addView(name, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        if (tag != null) {
            TextView badge = text(tag, 11, INK, true);
            badge.setPadding(dp(8), dp(3), dp(8), dp(3));
            badge.setBackground(rounded(SILVER, dp(8)));
            row.addView(badge);
        }
        if (endIcon != 0 && endAction != null) {
            View end = iconButton(endIcon, "Remove", view -> endAction.run());
            ((LinearLayout.LayoutParams) end.getLayoutParams()).width = dp(38);
            ((LinearLayout.LayoutParams) end.getLayoutParams()).height = dp(38);
            row.addView(end);
        }
        if (action != null) {
            row.setFocusable(true);
            row.setClickable(true);
            row.setOnClickListener(view -> action.run());
        }
        LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        params.bottomMargin = dp(8);
        row.setLayoutParams(params);
        return row;
    }

    private TextView section(String label) {
        TextView view = text(label, 11, SILVER_DARK, true);
        view.setLetterSpacing(0.2f);
        view.setPadding(0, dp(20), 0, dp(4));
        return view;
    }

    private TextView note(String value) {
        TextView view = text(value, 12, DIM, false);
        view.setPadding(0, dp(2), 0, dp(8));
        return view;
    }

    private TextView chip(String label) {
        TextView view = text(label, 12, TEXT, true);
        view.setPadding(dp(10), dp(5), dp(10), dp(5));
        view.setBackground(rounded(GLASS_STRONG, dp(8)));
        LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        params.rightMargin = dp(8);
        view.setLayoutParams(params);
        return view;
    }

    private GradientDrawable ring() {
        GradientDrawable shape = new GradientDrawable();
        shape.setColor(0x00000000);
        shape.setStroke(dp(2), SILVER);
        shape.setCornerRadius(dp(16));
        return shape;
    }

    private static GradientDrawable rounded(int color, int radius) {
        GradientDrawable shape = new GradientDrawable();
        shape.setColor(color);
        shape.setCornerRadius(radius);
        return shape;
    }

    private static GradientDrawable oval(int color) {
        GradientDrawable shape = new GradientDrawable();
        shape.setShape(GradientDrawable.OVAL);
        shape.setColor(color);
        return shape;
    }

    private TextView text(String value, float sp, int color, boolean bold) {
        TextView view = new TextView(this);
        view.setText(value);
        view.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        view.setTextColor(color);
        view.setTypeface(Typeface.create(bold ? "sans-serif-medium" : "sans-serif", Typeface.NORMAL));
        return view;
    }

    private static FrameLayout.LayoutParams match() {
        return new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT);
    }

    private int dp(int value) {
        return (int) (value * getResources().getDisplayMetrics().density + 0.5f);
    }
}
