package com.snakeleg.keys;

import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.os.SystemClock;
import android.view.MotionEvent;
import android.view.View;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.RuntimeEnvironment;
import org.robolectric.annotation.Config;
import org.robolectric.annotation.GraphicsMode;
import java.io.FileOutputStream;
import static org.junit.Assert.*;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34, manifest = Config.NONE)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
public class RenderTest {
    static final int W = 2400, H = 1080;
    KeysView make() {
        KeysView v = new KeysView(RuntimeEnvironment.getApplication());
        v.measure(View.MeasureSpec.makeMeasureSpec(W, View.MeasureSpec.EXACTLY), View.MeasureSpec.makeMeasureSpec(H, View.MeasureSpec.EXACTLY));
        v.layout(0, 0, W, H);
        return v;
    }
    void shot(KeysView v, String name) throws Exception {
        Bitmap b = Bitmap.createBitmap(W, H, Bitmap.Config.ARGB_8888);
        v.draw(new Canvas(b));
        try (FileOutputStream f = new FileOutputStream("/tmp/rshots/" + name + ".png")) { b.compress(Bitmap.CompressFormat.PNG, 100, f); }
    }
    void tap(KeysView v, float x, float y) { touch(v, MotionEvent.ACTION_DOWN, x, y); touch(v, MotionEvent.ACTION_UP, x, y); }
    void touch(KeysView v, int a, float x, float y) {
        long t = SystemClock.uptimeMillis();
        MotionEvent e = MotionEvent.obtain(t, t, a, x, y, 0); v.onTouchEvent(e); e.recycle();
    }
    // logical 1200x540 -> pixels
    float px(float x) { return x * 2; }

    @Test public void screens() throws Exception {
        new java.io.File("/tmp/rshots").mkdirs();
        KeysView v = make();
        v.getContext().getSharedPreferences("keys", 0).edit().clear().commit();
        v = make();
        assertEquals(48, v.lowNote()); assertEquals(72, v.highNote());
        // press the lowest white key (C3) and hold it
        float kx = v.rows.get(0).x0 + 10, ky = H - 100;
        touch(v, MotionEvent.ACTION_DOWN, kx, ky);
        assertEquals(1, v.refCount[48]);
        shot(v, "1-play-held");
        // glissando to the right
        float kw = (v.rows.get(0).x1 - v.rows.get(0).x0) / 15;
        touch(v, MotionEvent.ACTION_MOVE, kx + kw * 2, ky);
        assertEquals(0, v.refCount[48]); assertEquals(1, v.refCount[52]);
        touch(v, MotionEvent.ACTION_UP, kx + kw * 2, ky);
        assertEquals(0, v.refCount[52]);
        // black key C#3
        int n = v.hitKey(v.rows.get(0).x0 + kw, v.rows.get(0).y0 + 20, new float[1]);
        assertEquals(49, n);
        // channel popup: tap Channel, choose Ch 3
        tap(v, 3.5f * W / 8, px(60));
        assertEquals(KeysView.POP_CHAN, v.popup);
        shot(v, "2-channel-popup");
        tap(v, 3.5f * W / 8, v.popTop() + 6 * v.u + 2.5f * v.itemH());
        assertEquals(2, v.channel); assertEquals(KeysView.POP_NONE, v.popup);
        // scale: root D, Dorian
        tap(v, 5.5f * W / 8, px(60));
        tap(v, 5.5f * W / 8, v.popTop() + 6 * v.u + 2.5f * v.itemH());
        assertEquals(2, v.scaleRoot); assertEquals(KeysView.POP_SCALE, v.popup);
        shot(v, "3-scale-popup");
        tap(v, 6.5f * W / 8, v.popTop() + 6 * v.u + 3.5f * v.itemH());
        assertEquals(3, v.scaleMode);
        // second scale: A minor pentatonic
        tap(v, 5.5f * W / 8, px(60));
        tap(v, 4.5f * W / 8, v.popTop() + 6 * v.u + 1.5f * v.itemH());
        assertEquals(1, v.scaleEdit);
        tap(v, 5.5f * W / 8, v.popTop() + 6 * v.u + 9.5f * v.itemH());
        assertEquals(9, v.scale2Root); assertEquals(2, v.scale2Mode);
        shot(v, "7-scale2-popup");
        tap(v, 6.5f * W / 8, v.popTop() + 6 * v.u + 8.5f * v.itemH());
        assertEquals(8, v.scale2Mode); assertEquals(KeysView.POP_NONE, v.popup);
        assertTrue(v.inScale2(0)); assertFalse(v.inScale2(1)); assertFalse(v.inScale2(11));
        // hold: tap Hold, play a key, release -> still sounding
        tap(v, 4.5f * W / 8, px(60));
        assertTrue(v.hold);
        tap(v, kx, ky);
        assertTrue(v.sounding(48));
        shot(v, "4-scale-hold");
        tap(v, 4.5f * W / 8, px(60));
        assertFalse(v.sounding(48));
        // octave up
        tap(v, 1.5f * W / 8, px(60));
        assertEquals(60, v.lowNote());
        // setup: 2 rows, names all
        tap(v, 7.5f * W / 8, px(60));
        assertEquals(KeysView.PAGE_SETUP, v.page);
        tap(v, 1.5f * W / 8, v.setupItemTop() + 4.5f * v.setupItemH());
        assertEquals(4, v.keysMode);
        shot(v, "5-setup");
        tap(v, 7.5f * W / 8, px(60));
        assertEquals(KeysView.PAGE_PLAY, v.page);
        assertEquals(2, v.rows.size());
        // bend strip
        touch(v, MotionEvent.ACTION_DOWN, v.bendR.centerX(), v.bendR.top + 40);
        assertTrue(v.bendVal > 7000);
        shot(v, "6-two-rows-bend");
        touch(v, MotionEvent.ACTION_UP, v.bendR.centerX(), v.bendR.top + 40);
        assertEquals(0, v.bendVal);
        // Mod: each CC keeps its own position, drag is relative (no jump on touch)
        v.modCc = 1;
        touch(v, MotionEvent.ACTION_DOWN, v.modR.centerX(), v.modR.bottom - 10);
        assertEquals(0, v.modVals[1]);
        touch(v, MotionEvent.ACTION_MOVE, v.modR.centerX(), v.modR.bottom - 10 - v.modR.height() / 2);
        touch(v, MotionEvent.ACTION_UP, v.modR.centerX(), v.modR.bottom - 10 - v.modR.height() / 2);
        assertEquals(64, v.modVals[1], 1);
        v.modCc = 2; assertEquals(0, v.modVals[2]);
        v.modCc = 1; assertEquals(64, v.modVals[1], 1);
        touch(v, MotionEvent.ACTION_DOWN, v.modR.centerX(), v.modR.bottom - 5);
        touch(v, MotionEvent.ACTION_UP, v.modR.centerX(), v.modR.bottom - 5);
        assertEquals(64, v.modVals[1], 1);
        shot(v, "9-mod-kept");
        // 16:9 phone layout
        v.measure(View.MeasureSpec.makeMeasureSpec(1920, View.MeasureSpec.EXACTLY), View.MeasureSpec.makeMeasureSpec(1080, View.MeasureSpec.EXACTLY));
        v.layout(0, 0, 1920, 1080);
    }
}
