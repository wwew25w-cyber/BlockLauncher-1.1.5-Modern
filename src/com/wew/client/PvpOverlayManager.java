package com.wew.client;

import android.app.Activity;
import android.content.Context;
import android.graphics.Color;
import android.graphics.Typeface;
import android.os.BatteryManager;
import android.os.Handler;
import android.os.Looper;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

import net.zhuoweizhang.mcpelauncher.host.NativeHostBridge;

import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.LinkedHashMap;
import java.util.Locale;
import java.util.Map;

/**
 * In-game PvP HUD, Touch Action Buttons (F5, ZOOM, SPRINT, WEW), Custom Crosshair,
 * Variant B Touch Modal, and 1-finger Move HUD drag editor attached to LauncherActivity.
 */
public final class PvpOverlayManager {

    private static final class WidgetEntry {
        final String id;
        final View view;
        final float defX;
        final float defY;
        final boolean isTouchButton;

        WidgetEntry(String id, View view, float defX, float defY, boolean isTouchButton) {
            this.id = id;
            this.view = view;
            this.defX = defX;
            this.defY = defY;
            this.isTouchButton = isTouchButton;
        }
    }

    private final Activity activity;
    private final PvpConfig config;
    private final Handler uiHandler = new Handler(Looper.getMainLooper());
    private final SimpleDateFormat timeFormat = new SimpleDateFormat("HH:mm", Locale.getDefault());

    private FrameLayout overlayRoot;
    private CrosshairView crosshairView;
    private PvpTouchModal touchModal;
    private LinearLayout moveModeBanner;

    private TextView hudFps;
    private TextView hudCps;
    private TextView hudCoords;
    private TextView hudArmor;
    private TextView hudClock;

    private TextView btnWew;
    private TextView btnF5;
    private TextView btnZoom;
    private TextView btnSprint;

    private final Map<String, WidgetEntry> widgets = new LinkedHashMap<String, WidgetEntry>();

    private boolean attached = false;
    private boolean running = false;
    private boolean moveHudMode = false;
    private boolean zoomActive = false;
    private boolean sprintActive = false;

    private final Runnable refreshTick = new Runnable() {
        @Override
        public void run() {
            if (!running) return;
            updateLiveHudText();
            uiHandler.postDelayed(this, 120);
        }
    };

    public PvpOverlayManager(Activity activity) {
        this.activity = activity;
        this.config = new PvpConfig(activity);
    }

    public void attach() {
        if (attached) return;
        attached = true;

        overlayRoot = new FrameLayout(activity);
        overlayRoot.setClickable(false);
        overlayRoot.setFocusable(false);

        // 1. Center Crosshair (bottom-most overlay layer, non-touchable)
        crosshairView = new CrosshairView(activity);
        overlayRoot.addView(crosshairView, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        // 2. HUD Pills (top zones, cleanly out of the way of D-pad & hotbar)
        hudFps = makeHudPill("FPS: 0");
        hudCps = makeHudPill("CPS: 0");
        hudCoords = makeHudPill("XYZ: 0 / 0 / 0");
        hudArmor = makeHudPill("H:-- C:-- L:-- B:--");
        hudClock = makeHudPill("00:00  100%");

        registerWidget("fps", hudFps, 0.015f, 0.02f, false);
        registerWidget("cps", hudCps, 0.145f, 0.02f, false);
        registerWidget("coords", hudCoords, 0.015f, 0.11f, false);
        registerWidget("armor", hudArmor, 0.69f, 0.02f, false);
        registerWidget("clock", hudClock, 0.855f, 0.02f, false);

        // 3. Mobile Touch Action Buttons (for 2-4 finger claw gameplay)
        btnWew = new TextView(activity);
        btnWew.setText("WEW");
        btnWew.setTextColor(PvpTheme.ACCENT_CYAN);
        btnWew.setTextSize(12f);
        btnWew.setTypeface(Typeface.DEFAULT_BOLD);
        btnWew.setGravity(Gravity.CENTER);
        btnWew.setPadding(PvpTheme.dp(activity, 12), PvpTheme.dp(activity, 7),
                PvpTheme.dp(activity, 12), PvpTheme.dp(activity, 7));

        btnF5 = makeCircleActionButton("F5");
        btnZoom = makeCircleActionButton("ZOOM");
        btnSprint = makeCircleActionButton("SPR");

        registerWidget("btn_wew", btnWew, 0.56f, 0.02f, true);
        registerWidget("btn_f5", btnF5, 0.02f, 0.24f, true);
        registerWidget("btn_zoom", btnZoom, 0.02f, 0.41f, true);
        registerWidget("btn_sprint", btnSprint, 0.02f, 0.58f, true);

        wireButtonActions();

        // 4. Move HUD Mode Top Banner
        moveModeBanner = buildMoveHudBanner();
        moveModeBanner.setVisibility(View.GONE);
        FrameLayout.LayoutParams bannerLp = new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
                Gravity.TOP | Gravity.CENTER_HORIZONTAL);
        bannerLp.topMargin = PvpTheme.dp(activity, 10);
        overlayRoot.addView(moveModeBanner, bannerLp);

        // 5. Variant B Touch Modal (top-most layer)
        touchModal = new PvpTouchModal(activity, config, new PvpTouchModal.Callbacks() {
            @Override
            public void onConfigChanged() {
                applyConfig();
            }

            @Override
            public void onEnterMoveHud() {
                setMoveHudMode(true);
            }

            @Override
            public void onClosed() {
                applyConfig();
            }
        });
        overlayRoot.addView(touchModal.getRootView(), new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        activity.addContentView(overlayRoot, new ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        overlayRoot.addOnLayoutChangeListener(new View.OnLayoutChangeListener() {
            @Override
            public void onLayoutChange(View v, int l, int t, int r, int b, int ol, int ot, int orr, int ob) {
                if ((r - l) != (orr - ol) || (b - t) != (ob - ot)) {
                    positionAllWidgets();
                }
            }
        });

        applyConfig();
        overlayRoot.post(new Runnable() {
            @Override
            public void run() {
                positionAllWidgets();
            }
        });
    }

    public void onResume() {
        running = true;
        applyConfig();
        uiHandler.removeCallbacks(refreshTick);
        uiHandler.post(refreshTick);
    }

    public void onPause() {
        running = false;
        uiHandler.removeCallbacks(refreshTick);
        if (zoomActive) {
            zoomActive = false;
            syncFovToEngine();
        }
        if (sprintActive) {
            sprintActive = false;
            NativeHostBridge.injectKeySafe(KeyEvent.KEYCODE_CTRL_LEFT, false);
        }
    }

    public void onDestroy() {
        onPause();
        if (overlayRoot != null && overlayRoot.getParent() instanceof ViewGroup) {
            ((ViewGroup) overlayRoot.getParent()).removeView(overlayRoot);
        }
        attached = false;
    }

    private TextView makeHudPill(String initial) {
        TextView tv = new TextView(activity);
        tv.setText(initial);
        tv.setTextColor(PvpTheme.TEXT_PRIMARY);
        tv.setTextSize(11.5f);
        tv.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        tv.setPadding(PvpTheme.dp(activity, 9), PvpTheme.dp(activity, 5),
                PvpTheme.dp(activity, 9), PvpTheme.dp(activity, 5));
        tv.setSingleLine(true);
        return tv;
    }

    private TextView makeCircleActionButton(String label) {
        TextView tv = new TextView(activity);
        tv.setText(label);
        tv.setTextColor(PvpTheme.TEXT_PRIMARY);
        tv.setTextSize(11.5f);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setGravity(Gravity.CENTER);
        return tv;
    }

    private void registerWidget(String id, View view, float defX, float defY, boolean isTouchButton) {
        WidgetEntry entry = new WidgetEntry(id, view, defX, defY, isTouchButton);
        widgets.put(id, entry);
        FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
                Gravity.TOP | Gravity.LEFT);
        overlayRoot.addView(view, lp);
    }

    private LinearLayout buildMoveHudBanner() {
        LinearLayout bar = new LinearLayout(activity);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setBackground(PvpTheme.makeModalBg(activity));
        bar.setPadding(PvpTheme.dp(activity, 14), PvpTheme.dp(activity, 8),
                PvpTheme.dp(activity, 10), PvpTheme.dp(activity, 8));

        TextView hint = new TextView(activity);
        hint.setText("✥ Move HUD: двигай элементы пальцем");
        hint.setTextColor(PvpTheme.TEXT_PRIMARY);
        hint.setTextSize(12f);
        hint.setTypeface(Typeface.DEFAULT_BOLD);
        bar.addView(hint);

        TextView resetBtn = new TextView(activity);
        resetBtn.setText("Сброс");
        resetBtn.setTextColor(Color.parseColor("#FCA5A5"));
        resetBtn.setTextSize(11.5f);
        resetBtn.setTypeface(Typeface.DEFAULT_BOLD);
        resetBtn.setBackground(PvpTheme.makeRoundedBg(
                activity, Color.parseColor("#33EF4444"), PvpTheme.ACCENT_RED, 10, 1f));
        resetBtn.setPadding(PvpTheme.dp(activity, 10), PvpTheme.dp(activity, 6),
                PvpTheme.dp(activity, 10), PvpTheme.dp(activity, 6));
        resetBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                config.resetPositions();
                positionAllWidgets();
                Toast.makeText(activity, "Раскладка сброшена", Toast.LENGTH_SHORT).show();
            }
        });
        LinearLayout.LayoutParams rLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        rLp.leftMargin = PvpTheme.dp(activity, 12);
        bar.addView(resetBtn, rLp);

        TextView doneBtn = new TextView(activity);
        doneBtn.setText("Готово");
        doneBtn.setTextColor(Color.parseColor("#04121D"));
        doneBtn.setTextSize(12f);
        doneBtn.setTypeface(Typeface.DEFAULT_BOLD);
        doneBtn.setBackground(PvpTheme.makeGradientBg(
                activity, PvpTheme.ACCENT_GREEN, PvpTheme.ACCENT_CYAN, 0, 10, 0));
        doneBtn.setPadding(PvpTheme.dp(activity, 14), PvpTheme.dp(activity, 6),
                PvpTheme.dp(activity, 14), PvpTheme.dp(activity, 6));
        doneBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                setMoveHudMode(false);
            }
        });
        LinearLayout.LayoutParams dLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        dLp.leftMargin = PvpTheme.dp(activity, 8);
        bar.addView(doneBtn, dLp);

        return bar;
    }

    private void setMoveHudMode(boolean enable) {
        moveHudMode = enable;
        moveModeBanner.setVisibility(enable ? View.VISIBLE : View.GONE);
        applyConfig();
        positionAllWidgets();
    }

    private void applyConfig() {
        if (!attached) return;

        crosshairView.applyConfig(config);

        hudFps.setVisibility(config.isHudFps() ? View.VISIBLE : View.GONE);
        hudCps.setVisibility(config.isHudCps() ? View.VISIBLE : View.GONE);
        hudClock.setVisibility(config.isHudClockBattery() ? View.VISIBLE : View.GONE);
        hudCoords.setVisibility((config.isHudCoords() && (PvpGameState.inWorld || moveHudMode))
                ? View.VISIBLE : View.GONE);
        hudArmor.setVisibility((config.isHudArmor() && (PvpGameState.inWorld || moveHudMode))
                ? View.VISIBLE : View.GONE);

        btnF5.setVisibility(config.isF5ButtonEnabled() ? View.VISIBLE : View.GONE);
        btnZoom.setVisibility(config.isZoomButtonEnabled() ? View.VISIBLE : View.GONE);
        btnSprint.setVisibility(config.isSprintButtonEnabled() ? View.VISIBLE : View.GONE);
        btnWew.setVisibility(View.VISIBLE);

        int btnPx = PvpTheme.dp(activity, config.getTouchButtonSizeDp());
        float alpha = Math.max(0.35f, Math.min(1.0f, config.getTouchButtonOpacityPct() / 100f));

        for (TextView pill : new TextView[]{hudFps, hudCps, hudCoords, hudArmor, hudClock}) {
            pill.setBackground(PvpTheme.makeHudPillBg(activity, moveHudMode));
            pill.setAlpha(moveHudMode ? 1.0f : 0.92f);
        }

        btnWew.setBackground(PvpTheme.makeWewBadgeBg(activity, moveHudMode));
        btnWew.setAlpha(moveHudMode ? 1.0f : Math.max(0.65f, alpha));

        updateCircleButtonStyle(btnF5, btnPx, false, alpha);
        updateCircleButtonStyle(btnZoom, btnPx, zoomActive, alpha);
        updateCircleButtonStyle(btnSprint, btnPx, sprintActive, alpha);

        // Attach/detach drag handlers for HUD pills cleanly so gameplay touches pass through
        for (final WidgetEntry entry : widgets.values()) {
            if (!entry.isTouchButton) {
                if (moveHudMode) {
                    entry.view.setClickable(true);
                    entry.view.setOnTouchListener(makeDragListener(entry, null));
                } else {
                    entry.view.setClickable(false);
                    entry.view.setOnTouchListener(null);
                }
            }
        }

        syncFovToEngine();
        updateLiveHudText();
    }

    private void updateCircleButtonStyle(TextView btn, int sizePx, boolean active, float alpha) {
        ViewGroup.LayoutParams lp = btn.getLayoutParams();
        if (lp != null && (lp.width != sizePx || lp.height != sizePx)) {
            lp.width = sizePx;
            lp.height = sizePx;
            btn.setLayoutParams(lp);
        }
        btn.setBackground(PvpTheme.makeCircleButtonBg(activity, active, moveHudMode));
        btn.setTextColor(active ? Color.parseColor("#FFFFFF") : PvpTheme.TEXT_PRIMARY);
        btn.setAlpha(moveHudMode ? 1.0f : alpha);
    }

    private void wireButtonActions() {
        btnWew.setOnTouchListener(makeDragListener(widgets.get("btn_wew"), new Runnable() {
            @Override
            public void run() {
                if (touchModal.isShowing()) {
                    touchModal.hide();
                } else {
                    touchModal.show();
                }
            }
        }));

        btnF5.setOnTouchListener(makeDragListener(widgets.get("btn_f5"), new Runnable() {
            @Override
            public void run() {
                // Inject real Android KEYCODE_F5 (135) directly into MCPE AInputQueue
                NativeHostBridge.injectKeySafe(KeyEvent.KEYCODE_F5, true);
                uiHandler.postDelayed(new Runnable() {
                    @Override
                    public void run() {
                        NativeHostBridge.injectKeySafe(KeyEvent.KEYCODE_F5, false);
                    }
                }, 45);
            }
        }));

        btnSprint.setOnTouchListener(makeDragListener(widgets.get("btn_sprint"), new Runnable() {
            @Override
            public void run() {
                sprintActive = !sprintActive;
                NativeHostBridge.injectKeySafe(KeyEvent.KEYCODE_CTRL_LEFT, sprintActive);
                applyConfig();
            }
        }));

        // ZOOM supports both Hold mode and Toggle mode cleanly, plus drag in Move HUD mode
        final WidgetEntry zoomEntry = widgets.get("btn_zoom");
        btnZoom.setOnTouchListener(new View.OnTouchListener() {
            private float downRawX, downRawY, startX, startY;
            private boolean dragged = false;

            @Override
            public boolean onTouch(View v, MotionEvent ev) {
                if (moveHudMode) {
                    return handleDragEvent(zoomEntry, v, ev);
                }
                int action = ev.getActionMasked();
                if (action == MotionEvent.ACTION_DOWN) {
                    downRawX = ev.getRawX();
                    downRawY = ev.getRawY();
                    startX = v.getX();
                    startY = v.getY();
                    dragged = false;
                    if (config.isZoomHoldMode()) {
                        zoomActive = true;
                        syncFovToEngine();
                        applyConfig();
                    }
                    return true;
                } else if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
                    if (config.isZoomHoldMode()) {
                        zoomActive = false;
                        syncFovToEngine();
                        applyConfig();
                    } else if (action == MotionEvent.ACTION_UP) {
                        zoomActive = !zoomActive;
                        syncFovToEngine();
                        applyConfig();
                    }
                    return true;
                }
                return true;
            }

            private boolean handleDragEvent(WidgetEntry e, View v, MotionEvent ev) {
                int act = ev.getActionMasked();
                if (act == MotionEvent.ACTION_DOWN) {
                    downRawX = ev.getRawX();
                    downRawY = ev.getRawY();
                    startX = v.getX();
                    startY = v.getY();
                    dragged = false;
                    return true;
                } else if (act == MotionEvent.ACTION_MOVE) {
                    float dx = ev.getRawX() - downRawX;
                    float dy = ev.getRawY() - downRawY;
                    if (Math.abs(dx) > 6 || Math.abs(dy) > 6) dragged = true;
                    moveWidgetPixels(e, startX + dx, startY + dy);
                    return true;
                } else if (act == MotionEvent.ACTION_UP && dragged) {
                    saveWidgetPos(e);
                    return true;
                }
                return true;
            }
        });
    }

    private View.OnTouchListener makeDragListener(final WidgetEntry entry, final Runnable onTap) {
        return new View.OnTouchListener() {
            private float downRawX, downRawY, startX, startY;
            private boolean moved = false;

            @Override
            public boolean onTouch(View v, MotionEvent ev) {
                int act = ev.getActionMasked();
                if (act == MotionEvent.ACTION_DOWN) {
                    downRawX = ev.getRawX();
                    downRawY = ev.getRawY();
                    startX = v.getX();
                    startY = v.getY();
                    moved = false;
                    return true;
                } else if (act == MotionEvent.ACTION_MOVE) {
                    if (!moveHudMode) return true;
                    float dx = ev.getRawX() - downRawX;
                    float dy = ev.getRawY() - downRawY;
                    if (Math.abs(dx) > 6 || Math.abs(dy) > 6) moved = true;
                    if (moved) {
                        moveWidgetPixels(entry, startX + dx, startY + dy);
                    }
                    return true;
                } else if (act == MotionEvent.ACTION_UP) {
                    if (moveHudMode) {
                        if (moved) saveWidgetPos(entry);
                    } else if (onTap != null) {
                        onTap.run();
                    }
                    return true;
                }
                return true;
            }
        };
    }

    private void moveWidgetPixels(WidgetEntry entry, float targetX, float targetY) {
        int pw = overlayRoot.getWidth();
        int ph = overlayRoot.getHeight();
        if (pw <= 0 || ph <= 0) return;
        float maxX = Math.max(0f, pw - entry.view.getWidth());
        float maxY = Math.max(0f, ph - entry.view.getHeight());
        entry.view.setX(Math.max(0f, Math.min(maxX, targetX)));
        entry.view.setY(Math.max(0f, Math.min(maxY, targetY)));
    }

    private void saveWidgetPos(WidgetEntry entry) {
        int pw = overlayRoot.getWidth();
        int ph = overlayRoot.getHeight();
        if (pw <= 0 || ph <= 0) return;
        config.setPos(entry.id, entry.view.getX() / pw, entry.view.getY() / ph);
    }

    private void positionAllWidgets() {
        int pw = overlayRoot.getWidth();
        int ph = overlayRoot.getHeight();
        if (pw <= 0 || ph <= 0) {
            pw = activity.getResources().getDisplayMetrics().widthPixels;
            ph = activity.getResources().getDisplayMetrics().heightPixels;
        }
        for (WidgetEntry entry : widgets.values()) {
            float fx = config.getPosX(entry.id, entry.defX);
            float fy = config.getPosY(entry.id, entry.defY);
            float x = fx * pw;
            float y = fy * ph;
            int w = entry.view.getWidth();
            int h = entry.view.getHeight();
            if (w > 0) x = Math.min(x, Math.max(0f, pw - w));
            if (h > 0) y = Math.min(y, Math.max(0f, ph - h));
            entry.view.setX(Math.max(0f, x));
            entry.view.setY(Math.max(0f, y));
        }
    }

    private void syncFovToEngine() {
        if (zoomActive) {
            PvpGameState.requestFov((float) config.getZoomFov(), true);
        } else if (config.isCustomFovEnabled()) {
            PvpGameState.requestFov((float) config.getCustomFov(), true);
        } else {
            PvpGameState.requestFov(0f, false);
        }
    }

    private void updateLiveHudText() {
        if (!attached) return;

        if (config.isHudFps()) {
            int fps = NativeHostBridge.getLiveFpsSafe();
            hudFps.setText("FPS " + fps);
            hudFps.setTextColor(fps >= 55 ? Color.parseColor("#86EFAC")
                    : (fps >= 30 ? Color.parseColor("#FDE68A") : Color.parseColor("#FCA5A5")));
        }

        if (config.isHudCps()) {
            int cps = NativeHostBridge.getLiveCpsSafe();
            if (config.isHudPeakCps()) {
                int peak = NativeHostBridge.getPeakCpsSafe();
                hudCps.setText("CPS " + cps + " | " + peak);
            } else {
                hudCps.setText("CPS " + cps);
            }
        }

        boolean inWorld = PvpGameState.inWorld;
        if (config.isHudCoords()) {
            hudCoords.setVisibility((inWorld || moveHudMode) ? View.VISIBLE : View.GONE);
            if (inWorld) {
                int x = Math.round(PvpGameState.playerX);
                int y = Math.round(PvpGameState.playerY);
                int z = Math.round(PvpGameState.playerZ);
                String dir = PvpGameState.yawToCardinal(PvpGameState.playerYaw);
                hudCoords.setText("XYZ " + x + " " + y + " " + z + " [" + dir + "]");
            } else if (moveHudMode) {
                hudCoords.setText("XYZ 124 68 -42 [N]");
            }
        }

        if (config.isHudArmor()) {
            hudArmor.setVisibility((inWorld || moveHudMode) ? View.VISIBLE : View.GONE);
            if (inWorld) {
                StringBuilder sb = new StringBuilder();
                String[] tags = new String[]{"H:", "C:", "L:", "B:"};
                int shown = 0;
                for (int i = 0; i < 4; i++) {
                    int id = PvpGameState.armorIds[i];
                    int max = PvpGameState.getArmorMaxDurability(id);
                    if (id > 0 && max > 0) {
                        int rem = Math.max(0, max - PvpGameState.armorDamages[i]);
                        int pct = Math.min(100, (rem * 100) / max);
                        if (shown > 0) sb.append(" ");
                        sb.append(tags[i]).append(pct).append("%");
                        shown++;
                    }
                }
                if (shown == 0) {
                    hudArmor.setVisibility(moveHudMode ? View.VISIBLE : View.GONE);
                    if (moveHudMode) hudArmor.setText("H:100% C:88% L:92% B:100%");
                } else {
                    hudArmor.setText(sb.toString());
                }
            } else if (moveHudMode) {
                hudArmor.setText("H:100% C:88% L:92% B:100%");
            }
        }

        if (config.isHudClockBattery()) {
            String clockStr = timeFormat.format(new Date());
            int bat = getBatteryPercent();
            hudClock.setText(bat >= 0 ? (clockStr + "  " + bat + "%") : clockStr);
        }
    }

    private int getBatteryPercent() {
        try {
            BatteryManager bm = (BatteryManager) activity.getSystemService(Context.BATTERY_SERVICE);
            if (bm != null) {
                return bm.getIntProperty(BatteryManager.BATTERY_PROPERTY_CAPACITY);
            }
        } catch (Throwable ignored) {
        }
        return -1;
    }
}
