package net.zhuoweizhang.mcpelauncher.ui;

import android.os.Bundle;
import android.view.KeyEvent;

import com.wew.client.PvpOverlayManager;
import net.zhuoweizhang.mcpelauncher.host.NativeHostBridge;

/**
 * WEW CLIENT game host activity extending MCPE 1.1.5 MainActivity with in-game PvP HUD,
 * Variant B Touch Modal, and Move HUD editor (replacing legacy HoverCar wrench).
 */
public class LauncherActivity extends com.mojang.minecraftpe.MainActivity {

    private PvpOverlayManager pvpOverlay;

    @Override
    public void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        pvpOverlay = new PvpOverlayManager(this);
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        // Prevent Android 5-second KeyEvent ANR while MCPE is still loading assets before Frame #1
        if (NativeHostBridge.getLiveFpsSafe() <= 0) {
            return true;
        }
        return super.dispatchKeyEvent(event);
    }

    @Override
    protected void setupHoverCar() {
        // Replaced legacy BlockLauncher HoverCar wrench with WEW CLIENT PvP overlay
        if (pvpOverlay != null) {
            pvpOverlay.attach();
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (pvpOverlay != null) {
            getWindow().getDecorView().post(new Runnable() {
                @Override
                public void run() {
                    if (pvpOverlay != null) {
                        pvpOverlay.attach();
                        pvpOverlay.onResume();
                    }
                }
            });
        }
    }

    @Override
    protected void onPause() {
        if (pvpOverlay != null) {
            pvpOverlay.onPause();
        }
        super.onPause();
    }

    @Override
    public void onDestroy() {
        if (pvpOverlay != null) {
            pvpOverlay.onDestroy();
            pvpOverlay = null;
        }
        super.onDestroy();
    }
}
