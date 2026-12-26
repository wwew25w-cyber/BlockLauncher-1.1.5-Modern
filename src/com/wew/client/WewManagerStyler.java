package com.wew.client;

import android.app.ActionBar;
import android.app.ListActivity;
import android.graphics.Color;
import android.graphics.drawable.ColorDrawable;
import android.os.Build;
import android.view.View;
import android.view.Window;
import android.widget.ImageButton;
import android.widget.ListView;

/**
 * Applies WEW CLIENT Dark Crimson (or active theme) styling to legacy BlockLauncher
 * ListActivity managers (Scripts, Patches, Texture Packs) with zero risk to existing IDs.
 */
public final class WewManagerStyler {

    private WewManagerStyler() {}

    public static void styleManagerActivity(ListActivity act, String title, int fabId) {
        if (act == null) return;
        PvpConfig cfg = new PvpConfig(act);
        PvpTheme.applyTheme(cfg.getThemeIndex());

        Window w = act.getWindow();
        if (w != null && Build.VERSION.SDK_INT >= 21) {
            w.setStatusBarColor(PvpTheme.BG_SCREEN);
            w.setNavigationBarColor(PvpTheme.BG_SCREEN);
        }

        ActionBar ab = act.getActionBar();
        if (ab != null) {
            ab.setBackgroundDrawable(new ColorDrawable(PvpTheme.BG_CARD));
            if (title != null && !title.isEmpty()) {
                ab.setTitle(title);
            }
        }

        View content = act.findViewById(android.R.id.content);
        if (content != null) {
            content.setBackgroundColor(PvpTheme.BG_SCREEN);
        }

        ListView lv = act.getListView();
        if (lv != null) {
            lv.setBackgroundColor(PvpTheme.BG_SCREEN);
            lv.setCacheColorHint(PvpTheme.BG_SCREEN);
            lv.setDivider(new ColorDrawable(Color.TRANSPARENT));
            lv.setDividerHeight(PvpTheme.dp(act, 8));
            int pad = PvpTheme.dp(act, 12);
            lv.setPadding(pad, pad, pad, PvpTheme.dp(act, 84));
            lv.setClipToPadding(false);
        }

        if (fabId != 0) {
            View fab = act.findViewById(fabId);
            if (fab != null) {
                fab.setBackground(PvpTheme.makeGradientBg(
                        act, PvpTheme.PLAY_START, PvpTheme.PLAY_END,
                        PvpTheme.ACCENT_SOFT, 28, 1.2f));
                if (fab instanceof ImageButton) {
                    ((ImageButton) fab).setColorFilter(PvpTheme.PLAY_TEXT);
                }
            }
        }
    }
}
