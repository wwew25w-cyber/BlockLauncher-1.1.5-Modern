package com.wew.client;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.DialogInterface;
import android.content.Intent;
import android.graphics.Color;
import android.graphics.Typeface;
import android.net.Uri;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.TextView;
import android.widget.Toast;

import net.zhuoweizhang.mcpelauncher.host.NativeHostBridge;
import net.zhuoweizhang.mcpelauncher.ui.MainMenuOptionsActivity;
import net.zhuoweizhang.mcpelauncher.ui.ManagePatchesActivity;
import net.zhuoweizhang.mcpelauncher.ui.ManageScriptsActivity;
import net.zhuoweizhang.mcpelauncher.ui.ManageTexturepacksActivity;

/**
 * Variant B mobile-first Touch Modal ClickGUI for WEW CLIENT (Stage 1 + Stage 2).
 */
public final class PvpTouchModal {

    public interface Callbacks {
        void onConfigChanged();
        void onEnterMoveHud();
        void onClosed();
    }

    private static final int TAB_HUD = 0;
    private static final int TAB_VISUALS = 1;
    private static final int TAB_TOUCH = 2;
    private static final int TAB_FPS = 3;
    private static final int TAB_SCRIPTS = 4;

    private final Activity activity;
    private final PvpConfig config;
    private final Callbacks callbacks;

    private final FrameLayout scrim;
    private LinearLayout contentContainer;
    private TextView profileBadge;
    private final TextView[] tabButtons = new TextView[5];
    private int activeTab = TAB_HUD;

    public PvpTouchModal(Activity activity, PvpConfig config, Callbacks callbacks) {
        this.activity = activity;
        this.config = config;
        this.callbacks = callbacks;
        this.scrim = buildModalView();
        this.scrim.setVisibility(View.GONE);
    }

    public View getRootView() {
        return scrim;
    }

    public boolean isShowing() {
        return scrim.getVisibility() == View.VISIBLE;
    }

    private LinearLayout modalCard;
    private TextView modalTitle;
    private TextView modalAuthorPill;
    private TextView modalMoveHudBtn;
    private View modalTopDiv;
    private View modalBotDiv;

    public void show() {
        PvpTheme.applyTheme(config.getThemeIndex());
        applyModalTheme();
        refreshProfileBadge();
        renderActiveTab();
        scrim.setVisibility(View.VISIBLE);
        scrim.bringToFront();
        try {
            scrim.animate().cancel();
            scrim.setAlpha(0f);
            scrim.animate().alpha(1f).setDuration(135).start();
            if (modalCard != null) {
                modalCard.animate().cancel();
                modalCard.setScaleX(0.94f);
                modalCard.setScaleY(0.94f);
                modalCard.animate().scaleX(1f).scaleY(1f).setDuration(145).start();
            }
        } catch (Throwable ignored) {}
    }

    public void hide() {
        scrim.setVisibility(View.GONE);
        if (callbacks != null) callbacks.onClosed();
    }

    private void applyModalTheme() {
        if (modalCard != null) modalCard.setBackground(PvpTheme.makeModalBg(activity));
        if (modalTitle != null) modalTitle.setTextColor(PvpTheme.ACCENT_CYAN);
        if (modalAuthorPill != null) {
            modalAuthorPill.setTextColor(PvpTheme.ACCENT_SOFT);
            modalAuthorPill.setBackground(PvpTheme.makeRoundedBg(
                    activity, PvpTheme.BG_CARD_ALT, PvpTheme.BORDER_HUD, 12, 1f));
        }
        if (profileBadge != null) {
            profileBadge.setBackground(PvpTheme.makeRoundedBg(
                    activity, PvpTheme.BG_CARD_ALT, PvpTheme.BORDER_ACTIVE, 12, 1f));
        }
        if (modalTopDiv != null) modalTopDiv.setBackgroundColor(PvpTheme.BORDER_SUBTLE);
        if (modalBotDiv != null) modalBotDiv.setBackgroundColor(PvpTheme.BORDER_SUBTLE);
        if (modalMoveHudBtn != null) {
            modalMoveHudBtn.setTextColor(PvpTheme.PLAY_TEXT);
            modalMoveHudBtn.setBackground(PvpTheme.makeGradientBg(
                    activity, PvpTheme.PLAY_START, PvpTheme.PLAY_END,
                    PvpTheme.ACCENT_SOFT, 10, 1f));
        }
    }

    private FrameLayout buildModalView() {
        FrameLayout root = new FrameLayout(activity);
        root.setBackgroundColor(Color.parseColor("#8C000000"));
        root.setClickable(true);
        root.setFocusable(true);
        root.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                hide();
            }
        });

        int sw = activity.getResources().getDisplayMetrics().widthPixels;
        int sh = activity.getResources().getDisplayMetrics().heightPixels;
        int modalW = Math.min(Math.round(sw * 0.84f), PvpTheme.dp(activity, 640));
        int modalH = Math.min(Math.round(sh * 0.84f), PvpTheme.dp(activity, 370));

        modalCard = new LinearLayout(activity);
        modalCard.setOrientation(LinearLayout.VERTICAL);
        modalCard.setBackground(PvpTheme.makeModalBg(activity));
        modalCard.setClickable(true);
        FrameLayout.LayoutParams cardLp = new FrameLayout.LayoutParams(modalW, modalH, Gravity.CENTER);
        root.addView(modalCard, cardLp);

        // --- Header Bar ---
        LinearLayout header = new LinearLayout(activity);
        header.setOrientation(LinearLayout.HORIZONTAL);
        header.setGravity(Gravity.CENTER_VERTICAL);
        int hPad = PvpTheme.dp(activity, 14);
        int vPad = PvpTheme.dp(activity, 10);
        header.setPadding(hPad, vPad, hPad, vPad);

        modalTitle = new TextView(activity);
        modalTitle.setText("WEW CLIENT");
        modalTitle.setTextColor(PvpTheme.ACCENT_CYAN);
        modalTitle.setTextSize(16f);
        modalTitle.setTypeface(Typeface.DEFAULT_BOLD);
        header.addView(modalTitle);

        final String authorStr = NativeHostBridge.getAuthorTagSafe();
        final String authorUrl = NativeHostBridge.getAuthorUrlSafe();
        modalAuthorPill = new TextView(activity);
        modalAuthorPill.setText(authorStr != null ? authorStr : "");
        modalAuthorPill.setTextColor(PvpTheme.ACCENT_SOFT);
        modalAuthorPill.setTextSize(11f);
        modalAuthorPill.setTypeface(Typeface.DEFAULT_BOLD);
        modalAuthorPill.setBackground(PvpTheme.makeRoundedBg(
                activity, PvpTheme.BG_CARD_ALT, PvpTheme.BORDER_HUD, 12, 1f));
        modalAuthorPill.setPadding(PvpTheme.dp(activity, 9), PvpTheme.dp(activity, 4),
                PvpTheme.dp(activity, 9), PvpTheme.dp(activity, 4));
        LinearLayout.LayoutParams authLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        authLp.leftMargin = PvpTheme.dp(activity, 10);
        modalAuthorPill.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                if (authorUrl != null && !authorUrl.isEmpty()) {
                    try {
                        activity.startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(authorUrl)));
                    } catch (Exception ignored) {
                    }
                }
            }
        });
        header.addView(modalAuthorPill, authLp);

        View spacer = new View(activity);
        header.addView(spacer, new LinearLayout.LayoutParams(0, 1, 1f));

        profileBadge = new TextView(activity);
        profileBadge.setTextColor(PvpTheme.TEXT_PRIMARY);
        profileBadge.setTextSize(11f);
        profileBadge.setTypeface(Typeface.DEFAULT_BOLD);
        profileBadge.setBackground(PvpTheme.makeRoundedBg(
                activity, PvpTheme.BG_CARD_ALT, PvpTheme.BORDER_ACTIVE, 12, 1f));
        profileBadge.setPadding(PvpTheme.dp(activity, 10), PvpTheme.dp(activity, 5),
                PvpTheme.dp(activity, 10), PvpTheme.dp(activity, 5));
        profileBadge.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                cycleProfile();
            }
        });
        LinearLayout.LayoutParams profLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        profLp.rightMargin = PvpTheme.dp(activity, 8);
        header.addView(profileBadge, profLp);

        TextView closeBtn = new TextView(activity);
        closeBtn.setText("✕");
        closeBtn.setTextColor(Color.parseColor("#FCA5A5"));
        closeBtn.setTextSize(14f);
        closeBtn.setTypeface(Typeface.DEFAULT_BOLD);
        closeBtn.setGravity(Gravity.CENTER);
        closeBtn.setBackground(PvpTheme.makeRoundedBg(
                activity, Color.parseColor("#44EF4444"), PvpTheme.ACCENT_RED, 16, 1f));
        int closeSize = PvpTheme.dp(activity, 32);
        closeBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                hide();
            }
        });
        header.addView(closeBtn, new LinearLayout.LayoutParams(closeSize, closeSize));
        modalCard.addView(header);

        modalTopDiv = new View(activity);
        modalTopDiv.setBackgroundColor(PvpTheme.BORDER_SUBTLE);
        modalCard.addView(modalTopDiv, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 1));

        // --- Scrollable 2-column content ---
        ScrollView scroll = new ScrollView(activity);
        scroll.setFillViewport(true);
        contentContainer = new LinearLayout(activity);
        contentContainer.setOrientation(LinearLayout.VERTICAL);
        int cPad = PvpTheme.dp(activity, 12);
        contentContainer.setPadding(cPad, PvpTheme.dp(activity, 10), cPad, PvpTheme.dp(activity, 10));
        scroll.addView(contentContainer, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        modalCard.addView(scroll, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        modalBotDiv = new View(activity);
        modalBotDiv.setBackgroundColor(PvpTheme.BORDER_SUBTLE);
        modalCard.addView(modalBotDiv, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 1));

        // --- Bottom Navigation Bar ---
        LinearLayout bottomBar = new LinearLayout(activity);
        bottomBar.setOrientation(LinearLayout.HORIZONTAL);
        bottomBar.setGravity(Gravity.CENTER_VERTICAL);
        bottomBar.setPadding(PvpTheme.dp(activity, 10), PvpTheme.dp(activity, 8),
                PvpTheme.dp(activity, 10), PvpTheme.dp(activity, 8));

        String[] tabLabels = new String[]{"HUD", "Визуал", "Кнопки", "FPS", "Скрипты"};
        for (int i = 0; i < tabLabels.length; i++) {
            final int idx = i;
            TextView tb = new TextView(activity);
            tb.setText(tabLabels[i]);
            tb.setTextSize(12f);
            tb.setTypeface(Typeface.DEFAULT_BOLD);
            tb.setGravity(Gravity.CENTER);
            tb.setPadding(PvpTheme.dp(activity, 6), PvpTheme.dp(activity, 9),
                    PvpTheme.dp(activity, 6), PvpTheme.dp(activity, 9));
            tb.setOnClickListener(new View.OnClickListener() {
                @Override
                public void onClick(View v) {
                    activeTab = idx;
                    renderActiveTab();
                }
            });
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
            lp.rightMargin = PvpTheme.dp(activity, 6);
            bottomBar.addView(tb, lp);
            tabButtons[i] = tb;
        }

        modalMoveHudBtn = new TextView(activity);
        modalMoveHudBtn.setText("✥ Move HUD");
        modalMoveHudBtn.setTextColor(PvpTheme.PLAY_TEXT);
        modalMoveHudBtn.setTextSize(12f);
        modalMoveHudBtn.setTypeface(Typeface.DEFAULT_BOLD);
        modalMoveHudBtn.setGravity(Gravity.CENTER);
        modalMoveHudBtn.setBackground(PvpTheme.makeGradientBg(
                activity, PvpTheme.PLAY_START, PvpTheme.PLAY_END,
                PvpTheme.ACCENT_SOFT, 10, 1f));
        modalMoveHudBtn.setPadding(PvpTheme.dp(activity, 12), PvpTheme.dp(activity, 9),
                PvpTheme.dp(activity, 12), PvpTheme.dp(activity, 9));
        modalMoveHudBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                scrim.setVisibility(View.GONE);
                if (callbacks != null) callbacks.onEnterMoveHud();
            }
        });
        bottomBar.addView(modalMoveHudBtn, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        modalCard.addView(bottomBar);
        return root;
    }

    private void cycleProfile() {
        String cur = config.getActiveProfile();
        int idx = 0;
        for (int i = 0; i < PvpConfig.PROFILES.length; i++) {
            if (PvpConfig.PROFILES[i].equals(cur)) {
                idx = i;
                break;
            }
        }
        String next = PvpConfig.PROFILES[(idx + 1) % PvpConfig.PROFILES.length];
        config.setActiveProfile(next);
        refreshProfileBadge();
        renderActiveTab();
        notifyChanged();
        Toast.makeText(activity, "Профиль: " + next, Toast.LENGTH_SHORT).show();
    }

    private void refreshProfileBadge() {
        if (profileBadge != null) {
            profileBadge.setText("❖ " + config.getActiveProfile());
        }
    }

    private void updateTabStyles() {
        for (int i = 0; i < tabButtons.length; i++) {
            boolean sel = (i == activeTab);
            tabButtons[i].setTextColor(sel ? PvpTheme.ACCENT_CYAN : PvpTheme.TEXT_SECONDARY);
            tabButtons[i].setBackground(sel
                    ? PvpTheme.makeRoundedBg(activity, PvpTheme.TAB_SEL_BG, PvpTheme.ACCENT_CYAN, 10, 1f)
                    : PvpTheme.makeRoundedBg(activity, PvpTheme.BG_CARD, Color.TRANSPARENT, 10, 0f));
        }
    }

    private void renderActiveTab() {
        updateTabStyles();
        contentContainer.removeAllViews();

        if (activeTab == TAB_HUD) {
            addTwoColumnRow(
                    makeToggleCard("FPS Counter", "Живой счётчик кадров", config.isHudFps(), new ToggleHandler() {
                        @Override public void onToggle(boolean v) { config.setHudFps(v); notifyChanged(); }
                    }),
                    makeToggleCard("CPS Counter", "Тапы в секунду", config.isHudCps(), new ToggleHandler() {
                        @Override public void onToggle(boolean v) { config.setHudCps(v); notifyChanged(); }
                    })
            );
            addTwoColumnRow(
                    makeToggleCard("Target HUD", "Имя, HP и полоска цели", config.isHudTarget(), new ToggleHandler() {
                        @Override public void onToggle(boolean v) { config.setHudTarget(v); notifyChanged(); }
                    }),
                    makeToggleCard("Combo Counter", "Серия комбо-ударов", config.isHudCombo(), new ToggleHandler() {
                        @Override public void onToggle(boolean v) { config.setHudCombo(v); notifyChanged(); }
                    })
            );
            addTwoColumnRow(
                    makeToggleCard("Reach Display", "Дистанция удара (блоки)", config.isHudReach(), new ToggleHandler() {
                        @Override public void onToggle(boolean v) { config.setHudReach(v); notifyChanged(); }
                    }),
                    makeToggleCard("Координаты XYZ", "Позиция и компас", config.isHudCoords(), new ToggleHandler() {
                        @Override public void onToggle(boolean v) { config.setHudCoords(v); notifyChanged(); }
                    })
            );
            addTwoColumnRow(
                    makeToggleCard("Armor HUD", "Прочность брони (%)", config.isHudArmor(), new ToggleHandler() {
                        @Override public void onToggle(boolean v) { config.setHudArmor(v); notifyChanged(); }
                    }),
                    makeToggleCard("Часы и Батарея", "Время и заряд телефона", config.isHudClockBattery(), new ToggleHandler() {
                        @Override public void onToggle(boolean v) { config.setHudClockBattery(v); notifyChanged(); }
                    })
            );
            addTwoColumnRow(
                    makeToggleCard("Пик CPS", "Максимум рядом с CPS", config.isHudPeakCps(), new ToggleHandler() {
                        @Override public void onToggle(boolean v) { config.setHudPeakCps(v); notifyChanged(); }
                    }),
                    makeActionCard("Стиль HUD", PvpConfig.HUD_STYLE_NAMES[config.getHudStyle()], PvpTheme.ACCENT_CYAN, new Runnable() {
                        @Override public void run() {
                            config.setHudStyle(config.getHudStyle() + 1);
                            renderActiveTab();
                            notifyChanged();
                        }
                    })
            );
            addTwoColumnRow(
                    makeSliderCard("Размер HUD", config.getHudTextSizeSp(), 9, 16, "sp", new SliderHandler() {
                        @Override public void onValue(int val) { config.setHudTextSizeSp(val); notifyChanged(); }
                    }),
                    makeSliderCard("Прозрачность HUD", config.getHudOpacityPct(), 30, 100, "%", new SliderHandler() {
                        @Override public void onValue(int val) { config.setHudOpacityPct(val); notifyChanged(); }
                    })
            );
        } else if (activeTab == TAB_VISUALS) {
            // Stage 2: Native C++ PvP Visuals
            addTwoColumnRow(
                    makeToggleCard("No Hurt Cam", "Убрать тряску при уроне", config.isNoHurtCam(), new ToggleHandler() {
                        @Override public void onToggle(boolean v) { config.setNoHurtCam(v); notifyChanged(); }
                    }),
                    makeToggleCard("Fullbright", "Яркость в темноте", config.isFullbright(), new ToggleHandler() {
                        @Override public void onToggle(boolean v) { config.setFullbright(v); notifyChanged(); }
                    })
            );
            addTwoColumnRow(
                    makeToggleCard("Low Fire", "Убрать огонь на экране", config.isLowFire(), new ToggleHandler() {
                        @Override public void onToggle(boolean v) { config.setLowFire(v); notifyChanged(); }
                    }),
                    makeToggleCard("Weather Off", "Отключить дождь локально", config.isNoWeather(), new ToggleHandler() {
                        @Override public void onToggle(boolean v) { config.setNoWeather(v); notifyChanged(); }
                    })
            );
            addTwoColumnRow(
                    makeToggleCard("Time Changer", "Своё время суток", config.isTimeChangerOn(), new ToggleHandler() {
                        @Override public void onToggle(boolean v) { config.setTimeChangerOn(v); notifyChanged(); }
                    }),
                    makeActionCard("Время суток", PvpConfig.TIME_PRESET_NAMES[config.getTimePresetIndex()],
                            PvpTheme.ACCENT_AMBER, new Runnable() {
                                @Override public void run() {
                                    config.setTimePresetIndex(config.getTimePresetIndex() + 1);
                                    renderActiveTab();
                                    notifyChanged();
                                }
                            })
            );
            addTwoColumnRow(
                    makeToggleCard("Custom Hit Color", "Свой цвет удара", config.isCustomHitColorOn(), new ToggleHandler() {
                        @Override public void onToggle(boolean v) { config.setCustomHitColorOn(v); notifyChanged(); }
                    }),
                    makeActionCard("Цвет удара", PvpConfig.HIT_COLOR_NAMES[config.getHitColorIndex()],
                            config.getHitColor(), new Runnable() {
                                @Override public void run() {
                                    config.setHitColorIndex(config.getHitColorIndex() + 1);
                                    renderActiveTab();
                                    notifyChanged();
                                }
                            })
            );
            // Crosshair & FOV
            addTwoColumnRow(
                    makeToggleCard("Custom Crosshair", "Векторный прицел", config.isCrosshairEnabled(), new ToggleHandler() {
                        @Override public void onToggle(boolean v) { config.setCrosshairEnabled(v); notifyChanged(); }
                    }),
                    makeActionCard("Стиль прицела", PvpConfig.CROSSHAIR_STYLE_NAMES[config.getCrosshairStyle()],
                            PvpTheme.ACCENT_CYAN, new Runnable() {
                                @Override public void run() {
                                    config.setCrosshairStyle((config.getCrosshairStyle() + 1) % PvpConfig.CROSSHAIR_STYLE_NAMES.length);
                                    renderActiveTab();
                                    notifyChanged();
                                }
                            })
            );
            addTwoColumnRow(
                    makeActionCard("Цвет прицела", "Нажми чтобы сменить", config.getCrosshairColor(), new Runnable() {
                        @Override public void run() {
                            config.setCrosshairColorIndex(config.getCrosshairColorIndex() + 1);
                            renderActiveTab();
                            notifyChanged();
                        }
                    }),
                    makeSliderCard("Размер прицела", config.getCrosshairSizeDp(), 10, 32, "dp", new SliderHandler() {
                        @Override public void onValue(int val) { config.setCrosshairSizeDp(val); notifyChanged(); }
                    })
            );
            addTwoColumnRow(
                    makeToggleCard("Кастомный FOV", "Фиксировать угол обзора", config.isCustomFovEnabled(), new ToggleHandler() {
                        @Override public void onToggle(boolean v) { config.setCustomFovEnabled(v); notifyChanged(); }
                    }),
                    makeSliderCard("Угол FOV", config.getCustomFov(), 60, 110, "°", new SliderHandler() {
                        @Override public void onValue(int val) {
                            config.setCustomFov(val);
                            if (!config.isCustomFovEnabled()) {
                                config.setCustomFovEnabled(true);
                            }
                            notifyChanged();
                        }
                    }, new Runnable() {
                        @Override public void run() { renderActiveTab(); }
                    })
            );
            addTwoColumnRow(
                    makeSliderCard("Zoom (кнопка ZOOM)", config.getZoomFov(), 15, 45, "°", new SliderHandler() {
                        @Override public void onValue(int val) { config.setZoomFov(val); notifyChanged(); }
                    }),
                    makeInfoCard("GPU + C++ Движок", "Все визуалы и Hit Color работают без лагов")
            );
        } else if (activeTab == TAB_TOUCH) {
            addTwoColumnRow(
                    makeToggleCard("Кнопка F5", "Быстрая смена камеры", config.isF5ButtonEnabled(), new ToggleHandler() {
                        @Override public void onToggle(boolean v) { config.setF5ButtonEnabled(v); notifyChanged(); }
                    }),
                    makeToggleCard("Кнопка ZOOM", "Приближение камеры", config.isZoomButtonEnabled(), new ToggleHandler() {
                        @Override public void onToggle(boolean v) { config.setZoomButtonEnabled(v); notifyChanged(); }
                    })
            );
            addTwoColumnRow(
                    makeToggleCard("Кнопка SPRINT", "Toggle Sprint (авто-бег)", config.isSprintButtonEnabled(), new ToggleHandler() {
                        @Override public void onToggle(boolean v) { config.setSprintButtonEnabled(v); notifyChanged(); }
                    }),
                    makeActionCard("Режим ZOOM",
                            config.isZoomHoldMode() ? "Удержание (Hold)" : "Переключатель (Toggle)",
                            PvpTheme.ACCENT_PURPLE, new Runnable() {
                                @Override public void run() {
                                    config.setZoomHoldMode(!config.isZoomHoldMode());
                                    renderActiveTab();
                                    notifyChanged();
                                }
                            })
            );
            addTwoColumnRow(
                    makeToggleCard("Макросы чата", "3 быстрые кнопки на экране", config.isMacrosEnabled(), new ToggleHandler() {
                        @Override public void onToggle(boolean v) { config.setMacrosEnabled(v); notifyChanged(); }
                    }),
                    makeActionCard("Макрос 1 (нажми)", config.getMacroText(0), PvpTheme.ACCENT_CYAN, new Runnable() {
                        @Override public void run() { editMacroDialog(0); }
                    })
            );
            addTwoColumnRow(
                    makeActionCard("Макрос 2 (нажми)", config.getMacroText(1), PvpTheme.ACCENT_CYAN, new Runnable() {
                        @Override public void run() { editMacroDialog(1); }
                    }),
                    makeActionCard("Макрос 3 (нажми)", config.getMacroText(2), PvpTheme.ACCENT_CYAN, new Runnable() {
                        @Override public void run() { editMacroDialog(2); }
                    })
            );
            addTwoColumnRow(
                    makeSliderCard("Размер кнопок", config.getTouchButtonSizeDp(), 42, 72, "dp", new SliderHandler() {
                        @Override public void onValue(int val) { config.setTouchButtonSizeDp(val); notifyChanged(); }
                    }),
                    makeSliderCard("Прозрачность", config.getTouchButtonOpacityPct(), 35, 95, "%", new SliderHandler() {
                        @Override public void onValue(int val) { config.setTouchButtonOpacityPct(val); notifyChanged(); }
                    })
            );
            addTwoColumnRow(
                    makeToggleCard("Anti-Jump камеры", "Убирает резкий рывок при повороте", config.isCameraAntiJumpEnabled(), new ToggleHandler() {
                        @Override public void onToggle(boolean v) {
                            config.setCameraAntiJumpEnabled(v);
                            NativeHostBridge.setCameraAntiJumpSafe(v);
                            notifyChanged();
                        }
                    }),
                    makeActionCard("Форма кнопок", PvpConfig.BTN_SHAPE_NAMES[config.getTouchButtonShape()], PvpTheme.ACCENT_CYAN, new Runnable() {
                        @Override public void run() {
                            config.setTouchButtonShape(config.getTouchButtonShape() + 1);
                            renderActiveTab();
                            notifyChanged();
                        }
                    })
            );
        } else if (activeTab == TAB_FPS) {
            int fps = NativeHostBridge.getLiveFpsSafe();
            int cps = NativeHostBridge.getLiveCpsSafe();
            int peak = NativeHostBridge.getPeakCpsSafe();
            addTwoColumnRow(
                    makeInfoCard("Живая телеметрия", "FPS: " + fps + "  |  CPS: " + cps + " (пик " + peak + ")"),
                    makeActionCard("Сбросить пик CPS", "Обнулить рекорд CPS", PvpTheme.ACCENT_AMBER, new Runnable() {
                        @Override public void run() {
                            NativeHostBridge.resetPeakCpsSafe();
                            renderActiveTab();
                            Toast.makeText(activity, "Пик CPS сброшен", Toast.LENGTH_SHORT).show();
                        }
                    })
            );
            addTwoColumnRow(
                    makeActionCard("Тема клиента", PvpConfig.THEME_NAMES[config.getThemeIndex()], PvpTheme.ACCENT_CYAN, new Runnable() {
                        @Override public void run() {
                            config.setThemeIndex(config.getThemeIndex() + 1);
                            PvpTheme.applyTheme(config.getThemeIndex());
                            applyModalTheme();
                            renderActiveTab();
                            notifyChanged();
                        }
                    }),
                    makeToggleCard("WEW UI в Minecraft", "Тёмно-красное меню и хотбар (после рестарта)", config.isWewMcpeUiEnabled(), new ToggleHandler() {
                        @Override public void onToggle(boolean v) {
                            config.setWewMcpeUiEnabled(v);
                            NativeHostBridge.setWewMcpeUiEnabledSafe(v);
                            notifyChanged();
                        }
                    })
            );
            addTwoColumnRow(
                    makeActionCard("Сбросить раскладку HUD", "Вернуть виджеты по умолчанию", PvpTheme.ACCENT_RED, new Runnable() {
                        @Override public void run() {
                            config.resetPositions();
                            notifyChanged();
                            Toast.makeText(activity, "Позиции HUD сброшены", Toast.LENGTH_SHORT).show();
                        }
                    }),
                    makeInfoCard("Движок ARM64 JIT", "Dynarmic A32 + Direct EGL/GLESv3")
            );
        } else if (activeTab == TAB_SCRIPTS) {
            addTwoColumnRow(
                    makeActionCard("ModPE Скрипты (.js)", "Открыть менеджер скриптов", PvpTheme.ACCENT_PURPLE, new Runnable() {
                        @Override public void run() {
                            hide();
                            activity.startActivity(new Intent(activity, ManageScriptsActivity.class));
                        }
                    }),
                    makeActionCard("Патчи (.ptpatch)", "Открыть менеджер патчей", PvpTheme.ACCENT_GREEN, new Runnable() {
                        @Override public void run() {
                            hide();
                            Intent i = new Intent(activity, ManagePatchesActivity.class);
                            i.putExtra("prePatchConfigure", true);
                            activity.startActivity(i);
                        }
                    })
            );
            addTwoColumnRow(
                    makeActionCard("Текстурпаки", "Менеджер PvP-текстурпаков", PvpTheme.ACCENT_AMBER, new Runnable() {
                        @Override public void run() {
                            hide();
                            activity.startActivity(new Intent(activity, ManageTexturepacksActivity.class));
                        }
                    }),
                    makeActionCard("Настройки BlockLauncher", "Классические параметры BL", PvpTheme.ACCENT_CYAN, new Runnable() {
                        @Override public void run() {
                            hide();
                            activity.startActivity(new Intent(activity, MainMenuOptionsActivity.class));
                        }
                    })
            );
        }
    }

    private void editMacroDialog(final int idx) {
        final EditText input = new EditText(activity);
        input.setText(config.getMacroText(idx));
        input.setSingleLine(true);
        input.setSelection(input.getText().length());
        new AlertDialog.Builder(activity, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                .setTitle("Команда / текст для Макроса " + (idx + 1))
                .setView(input)
                .setPositiveButton("Сохранить", new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface dialog, int which) {
                        config.setMacroText(idx, input.getText().toString());
                        renderActiveTab();
                        notifyChanged();
                    }
                })
                .setNegativeButton("Отмена", null)
                .show();
    }

    private void addTwoColumnRow(View left, View right) {
        LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams rowLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        rowLp.bottomMargin = PvpTheme.dp(activity, 8);

        LinearLayout.LayoutParams lLp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1f);
        lLp.rightMargin = PvpTheme.dp(activity, 5);
        row.addView(left, lLp);

        LinearLayout.LayoutParams rLp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1f);
        rLp.leftMargin = PvpTheme.dp(activity, 5);
        row.addView(right, rLp);

        contentContainer.addView(row, rowLp);
    }

    private interface ToggleHandler {
        void onToggle(boolean newValue);
    }

    private interface SliderHandler {
        void onValue(int val);
    }

    private View makeToggleCard(String title, String subtitle, boolean initial, final ToggleHandler handler) {
        final boolean[] state = new boolean[]{initial};
        final LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.HORIZONTAL);
        card.setGravity(Gravity.CENTER_VERTICAL);
        int p = PvpTheme.dp(activity, 12);
        card.setPadding(p, PvpTheme.dp(activity, 10), p, PvpTheme.dp(activity, 10));
        card.setMinimumHeight(PvpTheme.dp(activity, 56));
        card.setBackground(PvpTheme.makeCardBg(activity, initial));

        LinearLayout textCol = new LinearLayout(activity);
        textCol.setOrientation(LinearLayout.VERTICAL);
        TextView tvTitle = new TextView(activity);
        tvTitle.setText(title);
        tvTitle.setTextColor(PvpTheme.TEXT_PRIMARY);
        tvTitle.setTextSize(13f);
        tvTitle.setTypeface(Typeface.DEFAULT_BOLD);
        textCol.addView(tvTitle);

        TextView tvSub = new TextView(activity);
        tvSub.setText(subtitle);
        tvSub.setTextColor(PvpTheme.TEXT_SECONDARY);
        tvSub.setTextSize(10.5f);
        textCol.addView(tvSub);
        card.addView(textCol, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final TextView pill = new TextView(activity);
        pill.setTextSize(11f);
        pill.setTypeface(Typeface.DEFAULT_BOLD);
        pill.setGravity(Gravity.CENTER);
        pill.setPadding(PvpTheme.dp(activity, 10), PvpTheme.dp(activity, 5),
                PvpTheme.dp(activity, 10), PvpTheme.dp(activity, 5));
        styleSwitchPill(pill, initial);
        card.addView(pill, new LinearLayout.LayoutParams(
                PvpTheme.dp(activity, 54), ViewGroup.LayoutParams.WRAP_CONTENT));

        card.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                state[0] = !state[0];
                card.setBackground(PvpTheme.makeCardBg(activity, state[0]));
                styleSwitchPill(pill, state[0]);
                handler.onToggle(state[0]);
            }
        });
        return card;
    }

    private void styleSwitchPill(TextView pill, boolean on) {
        pill.setText(on ? "ON" : "OFF");
        pill.setTextColor(on ? PvpTheme.SWITCH_ON_TEXT : PvpTheme.TEXT_SECONDARY);
        pill.setBackground(on
                ? PvpTheme.makeGradientBg(activity, PvpTheme.PLAY_START, PvpTheme.ACCENT_CYAN, 0, 14, 0)
                : PvpTheme.makeRoundedBg(activity, PvpTheme.BG_CARD, PvpTheme.BORDER_SUBTLE, 14, 1f));
    }

    private View makeActionCard(String title, String value, int accentColor, final Runnable onClick) {
        LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setGravity(Gravity.CENTER_VERTICAL);
        int p = PvpTheme.dp(activity, 12);
        card.setPadding(p, PvpTheme.dp(activity, 10), p, PvpTheme.dp(activity, 10));
        card.setMinimumHeight(PvpTheme.dp(activity, 56));
        card.setBackground(PvpTheme.makeCardBg(activity, false));

        TextView tvTitle = new TextView(activity);
        tvTitle.setText(title);
        tvTitle.setTextColor(PvpTheme.TEXT_PRIMARY);
        tvTitle.setTextSize(13f);
        tvTitle.setTypeface(Typeface.DEFAULT_BOLD);
        card.addView(tvTitle);

        TextView tvVal = new TextView(activity);
        tvVal.setText(value);
        tvVal.setTextColor(accentColor);
        tvVal.setTextSize(11.5f);
        tvVal.setTypeface(Typeface.DEFAULT_BOLD);
        card.addView(tvVal);

        card.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                onClick.run();
            }
        });
        return card;
    }

    private View makeInfoCard(String title, String body) {
        LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setGravity(Gravity.CENTER_VERTICAL);
        int p = PvpTheme.dp(activity, 12);
        card.setPadding(p, PvpTheme.dp(activity, 10), p, PvpTheme.dp(activity, 10));
        card.setMinimumHeight(PvpTheme.dp(activity, 56));
        card.setBackground(PvpTheme.makeRoundedBg(activity, Color.parseColor("#111622"), PvpTheme.BORDER_SUBTLE, 14, 1f));

        TextView tvTitle = new TextView(activity);
        tvTitle.setText(title);
        tvTitle.setTextColor(PvpTheme.TEXT_SECONDARY);
        tvTitle.setTextSize(12f);
        tvTitle.setTypeface(Typeface.DEFAULT_BOLD);
        card.addView(tvTitle);

        TextView tvBody = new TextView(activity);
        tvBody.setText(body);
        tvBody.setTextColor(PvpTheme.TEXT_PRIMARY);
        tvBody.setTextSize(11.5f);
        card.addView(tvBody);
        return card;
    }

    private View makeSliderCard(final String title, int initial, final int min, int max,
                                final String suffix, final SliderHandler handler) {
        return makeSliderCard(title, initial, min, max, suffix, handler, null);
    }

    private View makeSliderCard(final String title, int initial, final int min, int max,
                                final String suffix, final SliderHandler handler, final Runnable onRelease) {
        LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.VERTICAL);
        int p = PvpTheme.dp(activity, 12);
        card.setPadding(p, PvpTheme.dp(activity, 8), p, PvpTheme.dp(activity, 8));
        card.setMinimumHeight(PvpTheme.dp(activity, 56));
        card.setBackground(PvpTheme.makeCardBg(activity, false));

        LinearLayout top = new LinearLayout(activity);
        top.setOrientation(LinearLayout.HORIZONTAL);
        TextView tvTitle = new TextView(activity);
        tvTitle.setText(title);
        tvTitle.setTextColor(PvpTheme.TEXT_PRIMARY);
        tvTitle.setTextSize(12.5f);
        tvTitle.setTypeface(Typeface.DEFAULT_BOLD);
        top.addView(tvTitle, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final TextView tvVal = new TextView(activity);
        tvVal.setText(initial + suffix);
        tvVal.setTextColor(PvpTheme.ACCENT_CYAN);
        tvVal.setTextSize(12.5f);
        tvVal.setTypeface(Typeface.DEFAULT_BOLD);
        top.addView(tvVal);
        card.addView(top);

        SeekBar sb = new SeekBar(activity);
        sb.setMax(max - min);
        sb.setProgress(Math.max(0, Math.min(max - min, initial - min)));
        sb.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override
            public void onProgressChanged(SeekBar seekBar, int progress, boolean fromUser) {
                int val = min + progress;
                tvVal.setText(val + suffix);
                if (fromUser) handler.onValue(val);
            }
            @Override public void onStartTrackingTouch(SeekBar seekBar) {}
            @Override public void onStopTrackingTouch(SeekBar seekBar) {
                if (onRelease != null) onRelease.run();
            }
        });
        card.addView(sb, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        return card;
    }

    private void notifyChanged() {
        if (callbacks != null) callbacks.onConfigChanged();
    }
}
