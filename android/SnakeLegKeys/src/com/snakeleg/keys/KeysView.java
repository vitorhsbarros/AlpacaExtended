package com.snakeleg.keys;

import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.media.midi.MidiDeviceInfo;
import android.text.TextUtils;
import android.text.TextPaint;
import android.util.SparseArray;
import android.view.MotionEvent;
import android.view.View;

import java.util.ArrayList;
import java.util.List;

/**
 * The whole app is drawn here, in the Polyend Tracker "Anniversary" look:
 * a title bar, eight soft buttons, Bend/Mod strips and the keys. Lists drop down
 * under their button like the Tracker's own lists. Designed on a 1200x540 grid.
 */
public class KeysView extends View implements MidiOut.Listener {
    // palette (stock Anniversary)
    static final int ACT = 0xFFC9C9CA, RED = 0xFFDD2020, G22 = 0xFF222222, G57 = 0xFF575757,
            INACT = 0xFF303030, WHITE = 0xFFFFFFFF, DIM = 0xFF8A8A8A, BTN = 0xFF0E0E0E,
            WELL = 0xFF0A0A0A, BLACK = 0xFF000000, OUTSCALE = 0xFF4A4A4B, BKEY = 0xFF1A1A1A;

    static final String[] NAMES = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    static final int[] WHITE_PC = {0, 2, 4, 5, 7, 9, 11};
    static final String[] MODE_NAMES = {"Off", "Major", "Minor", "Dorian", "Phrygian", "Lydian", "Mixolyd", "Pent Maj", "Pent Min", "Blues"};
    static final String[] MODE_SHORT = {"Off", "Maj", "Min", "Dor", "Phr", "Lyd", "Mix", "PMaj", "PMin", "Blues"};
    static final int[][] MODES = {null, {0, 2, 4, 5, 7, 9, 11}, {0, 2, 3, 5, 7, 8, 10}, {0, 2, 3, 5, 7, 9, 10},
            {0, 1, 3, 5, 7, 8, 10}, {0, 2, 4, 6, 7, 9, 11}, {0, 2, 4, 5, 7, 9, 10}, {0, 2, 4, 7, 9}, {0, 3, 5, 7, 10},
            {0, 3, 5, 6, 7, 10}};
    static final int[] VEL_FIXED = {127, 110, 100, 90, 80, 64, 40};
    static final String[] KEYS_NAMES = {"1 oct", "1.5 oct", "2 oct", "3 oct", "2 rows"};
    static final int[] KEYS_WHITE = {8, 11, 15, 22, 15};
    static final String[] CURVES = {"Soft", "Linear", "Hard"};
    static final String[] NAME_MODES = {"Off", "C only", "All"};
    static final int[] MOD_CCS = {1, 110, 111, 112, 113, 114, 115};
    // Tracker CE: CC 1 = cutoff on sample instruments, CC 110-115 = synth macros 1-6 (selected instrument)
    static final String[] MOD_NAMES = {"CC1 Cutoff", "Macro 1", "Macro 2", "Macro 3", "Macro 4", "Macro 5", "Macro 6"};
    static final String[] STRIPS = {"Off", "Bend", "Mod", "Bend+Mod"};

    // settings (saved)
    int baseOct = 3, channel = 0, velFixed = 100, velMode = 0, curve = 1, keysMode = 2, names = 1,
            modCc = 0, strips = 3, scaleRoot = 0, scaleMode = 0, scale2Root = 9, scale2Mode = 0, scaleEdit = 0;
    boolean hold = false;

    // state
    static final int PAGE_PLAY = 0, PAGE_SETUP = 1;
    static final int POP_NONE = 0, POP_VEL = 1, POP_CHAN = 2, POP_SCALE = 3;
    int page = PAGE_PLAY, popup = POP_NONE, setupSel = 0, flashBtn = -1;
    final int[] refCount = new int[128];
    final boolean[] latched = new boolean[128];
    int soundingCh = 0;
    int bendVal = 0;
    final int[] modVals = new int[MOD_CCS.length];   // each Mod CC keeps its own position
    float modGrabY, modGrabVal;

    final MidiOut midi;
    final SharedPreferences prefs;

    // layout
    float W, H, u, bw, dp;
    static java.lang.reflect.Method unbuffered;
    static {
        try { unbuffered = View.class.getMethod("requestUnbufferedDispatch", MotionEvent.class); }
        catch (Exception e) { unbuffered = null; }
    }
    RectF bendR = new RectF(), modR = new RectF();
    final List<Row> rows = new ArrayList<>();

    static class Row { float x0, x1, y0, y1; int startNote, nWhite; }

    // touch targets
    static final int T_KEY = 1, T_BEND = 2, T_MOD = 3, T_BTN = 4, T_POP = 5, T_NONE = 6;
    static class Touch { int type, note = -1, btn = -1; }
    final SparseArray<Touch> touches = new SparseArray<>();

    final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
    final TextPaint tp = new TextPaint(Paint.ANTI_ALIAS_FLAG);
    final Typeface regular, bold;
    final RectF r = new RectF();

    public KeysView(Context ctx) {
        super(ctx);
        regular = font(ctx, "JetBrainsMono-Regular.ttf", Typeface.MONOSPACE);
        bold = font(ctx, "JetBrainsMono-Bold.ttf", Typeface.create(Typeface.MONOSPACE, Typeface.BOLD));
        prefs = ctx.getSharedPreferences("keys", Context.MODE_PRIVATE);
        load();
        String out = prefs.contains("output") ? prefs.getString("output", null) : null;
        midi = new MidiOut(ctx, this, out);
        soundingCh = channel;
        setKeepScreenOn(true);
        dp = ctx.getResources().getDisplayMetrics().density;
    }

    static Typeface font(Context ctx, String file, Typeface fallback) {
        try { return Typeface.createFromAsset(ctx.getAssets(), file); } catch (RuntimeException e) { return fallback; }
    }

    // ---------------------------------------------------------------- settings
    void load() {
        baseOct = prefs.getInt("baseOct", 3);
        channel = prefs.getInt("channel", 0);
        velFixed = prefs.getInt("velFixed", 100);
        velMode = prefs.getInt("velMode", 0);
        curve = prefs.getInt("curve", 1);
        keysMode = prefs.getInt("keysMode", 2);
        names = prefs.getInt("names", 1);
        modCc = prefs.getInt("modCc", 0);
        strips = prefs.getInt("strips", 3);
        scaleRoot = prefs.getInt("scaleRoot", 0);
        scaleMode = prefs.getInt("scaleMode", 0);
        scale2Root = prefs.getInt("scale2Root", 9);
        scale2Mode = prefs.getInt("scale2Mode", 0);
        if (modCc >= MOD_CCS.length) modCc = 0;
        for (int i = 0; i < modVals.length; i++) modVals[i] = prefs.getInt("modVal" + i, 0);
    }

    void save() {
        SharedPreferences.Editor e = prefs.edit()
                .putInt("baseOct", baseOct).putInt("channel", channel).putInt("velFixed", velFixed)
                .putInt("velMode", velMode).putInt("curve", curve).putInt("keysMode", keysMode)
                .putInt("names", names).putInt("modCc", modCc).putInt("strips", strips)
                .putInt("scaleRoot", scaleRoot).putInt("scaleMode", scaleMode)
                .putInt("scale2Root", scale2Root).putInt("scale2Mode", scale2Mode);
        for (int i = 0; i < modVals.length; i++) e.putInt("modVal" + i, modVals[i]);
        if (midi.wanted() == null) e.remove("output"); else e.putString("output", midi.wanted());
        e.apply();
    }

    void shutdown() { allNotesOff(); midi.close(); }

    boolean back() {
        if (popup != POP_NONE) { popup = POP_NONE; invalidate(); return true; }
        if (page == PAGE_SETUP) { page = PAGE_PLAY; save(); relayout(); invalidate(); return true; }
        return false;
    }

    @Override public void onMidiChanged() { invalidate(); }

    // ---------------------------------------------------------------- notes
    int velocityFor(float frac) {
        if (velMode == 0) return velFixed;
        // higher on the key = softer
        float f = Math.max(0f, Math.min(1f, frac));
        if (curve == 0) f = (float) Math.sqrt(f);
        else if (curve == 2) f = f * f;
        return Math.max(1, Math.min(127, Math.round(15 + f * 112)));
    }

    void press(int note, int vel) {
        if (note < 0 || note > 127) return;
        if (latched[note]) { midi.noteOff(soundingCh, note); latched[note] = false; refCount[note] = 0; }
        if (refCount[note]++ == 0) midi.noteOn(soundingCh, note, vel);
    }

    void release(int note) {
        if (note < 0 || note > 127 || refCount[note] == 0) return;
        if (--refCount[note] == 0) {
            if (hold) latched[note] = true;
            else midi.noteOff(soundingCh, note);
        }
    }

    void releaseLatched() {
        for (int n = 0; n < 128; n++) if (latched[n]) { latched[n] = false; if (refCount[n] == 0) midi.noteOff(soundingCh, n); }
    }

    void allNotesOff() {
        for (int n = 0; n < 128; n++) {
            if (refCount[n] > 0 || latched[n]) midi.noteOff(soundingCh, n);
            refCount[n] = 0; latched[n] = false;
        }
        for (int i = 0; i < touches.size(); i++) {
            Touch t = touches.valueAt(i);
            if (t.type == T_KEY) t.type = T_NONE;
        }
        if (bendVal != 0) { bendVal = 0; midi.bend(soundingCh, 0); }
        soundingCh = channel;
        invalidate();
    }

    boolean sounding(int n) { return n >= 0 && n < 128 && (refCount[n] > 0 || latched[n]); }

    boolean inScale(int pc) { return scaleMode == 0 || inMode(pc, scaleRoot, scaleMode); }
    boolean inScale2(int pc) { return scale2Mode != 0 && inMode(pc, scale2Root, scale2Mode); }
    static boolean inMode(int pc, int root, int mode) {
        int d = ((pc - root) % 12 + 12) % 12;
        for (int s : MODES[mode]) if (s == d) return true;
        return false;
    }

    // ---------------------------------------------------------------- layout
    @Override protected void onSizeChanged(int w, int h, int ow, int oh) { relayout(); }

    void relayout() {
        W = getWidth(); H = getHeight();
        if (W == 0 || H == 0) return;
        u = Math.min(W / 1200f, H / 540f);
        bw = W / 8f;
        float top = 104 * u, bot = H - 10 * u, x = 10 * u, sw = 42 * u;
        boolean showBend = strips == 1 || strips == 3, showMod = strips == 2 || strips == 3;
        float stripBot = bot - 18 * u;
        bendR.setEmpty(); modR.setEmpty();
        if (showBend) { bendR.set(x, top + 4 * u, x + sw, stripBot); x += sw + 10 * u; }
        if (showMod) { modR.set(x, top + 4 * u, x + sw, stripBot); x += sw + 10 * u; }
        // keep the keys off the screen's right edge: phones with gesture navigation hold back
        // touches near the edge for a moment to see if they are a Back swipe
        float edge = Math.max(10 * u, 24 * dp);
        float kx0 = (showBend || showMod) ? x + 4 * u : edge, kx1 = W - edge;
        rows.clear();
        excludeEdges(top, bot);
        int nWhite = KEYS_WHITE[keysMode];
        if (keysMode == 4) {
            float mid = (top + bot) / 2;
            rows.add(row(kx0, kx1, top, mid - 5 * u, baseOct + 1, nWhite));
            rows.add(row(kx0, kx1, mid + 5 * u, bot, baseOct, nWhite));
        } else {
            rows.add(row(kx0, kx1, top, bot, baseOct, nWhite));
        }
    }

    /** Ask Android 10+ not to treat touches on the keys' lower part as edge gestures (max 200 dp per edge). */
    void excludeEdges(float top, float bot) {
        if (android.os.Build.VERSION.SDK_INT < 29) return;
        int h = (int) Math.min(bot - top, 200 * dp);
        List<android.graphics.Rect> ex = new ArrayList<>();
        int w = (int) (48 * dp);
        ex.add(new android.graphics.Rect(0, (int) bot - h, w, (int) bot));
        ex.add(new android.graphics.Rect((int) W - w, (int) bot - h, (int) W, (int) bot));
        try {
            View.class.getMethod("setSystemGestureExclusionRects", List.class).invoke(this, ex);
        } catch (Exception ignored) {}
    }

    Row row(float x0, float x1, float y0, float y1, int oct, int nWhite) {
        Row rw = new Row();
        rw.x0 = x0; rw.x1 = x1; rw.y0 = y0; rw.y1 = y1; rw.nWhite = nWhite; rw.startNote = (oct + 1) * 12;
        return rw;
    }

    int lowNote() { return (baseOct + 1) * 12; }
    int highNote() {
        int nw = KEYS_WHITE[keysMode] - 1;
        int top = (baseOct + 1 + (keysMode == 4 ? 1 : 0)) * 12 + (nw / 7) * 12 + WHITE_PC[nw % 7];
        return top;
    }
    static String noteName(int n) { return NAMES[((n % 12) + 12) % 12] + (n / 12 - 1); }

    /** Note under (x, y) in a row, or -1. Also returns the touch depth (0 top .. 1 bottom) in depth[0]. */
    int hitKey(float x, float y, float[] depth) {
        for (Row rw : rows) {
            if (y < rw.y0 || y > rw.y1 || x < rw.x0 || x > rw.x1) continue;
            float kw = (rw.x1 - rw.x0) / rw.nWhite, bh = (rw.y1 - rw.y0) * 0.6f, bwid = kw * 0.62f;
            int i = (int) Math.min(rw.nWhite - 1, (x - rw.x0) / kw);
            if (y < rw.y0 + bh) {
                // black key to the right of white key i, or to the left (right of i-1)
                for (int j = i - 1; j <= i; j++) {
                    if (j < 0 || j >= rw.nWhite - 1) continue;
                    int pc = WHITE_PC[j % 7];
                    if (pc == 4 || pc == 11) continue;
                    float bx = rw.x0 + (j + 1) * kw - bwid / 2;
                    if (x >= bx && x <= bx + bwid) {
                        depth[0] = (y - rw.y0) / bh;
                        return rw.startNote + (j / 7) * 12 + pc + 1;
                    }
                }
            }
            depth[0] = (y - rw.y0) / (rw.y1 - rw.y0);
            return rw.startNote + (i / 7) * 12 + WHITE_PC[i % 7];
        }
        return -1;
    }

    // ---------------------------------------------------------------- touch
    final float[] depth = new float[1];

    @Override public boolean onTouchEvent(MotionEvent e) {
        int a = e.getActionMasked();
        if (a == MotionEvent.ACTION_DOWN && unbuffered != null) {
            // Android 11+: deliver touches as they come instead of once per frame (lower latency)
            try { unbuffered.invoke(this, e); } catch (Exception ignored) {}
        }
        switch (a) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN: {
                int idx = e.getActionIndex();
                down(e.getPointerId(idx), e.getX(idx), e.getY(idx));
                break;
            }
            case MotionEvent.ACTION_MOVE:
                for (int i = 0; i < e.getPointerCount(); i++) move(e.getPointerId(i), e.getX(i), e.getY(i));
                break;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP: {
                int idx = e.getActionIndex();
                up(e.getPointerId(idx), e.getX(idx), e.getY(idx));
                break;
            }
            case MotionEvent.ACTION_CANCEL:
                for (int i = 0; i < e.getPointerCount(); i++) up(e.getPointerId(i), -1, -1);
                break;
        }
        invalidate();
        return true;
    }

    void down(int id, float x, float y) {
        Touch t = new Touch();
        touches.put(id, t);
        if (popup != POP_NONE) {
            t.type = T_POP;
            popupTap(x, y);
            return;
        }
        if (y >= 34 * u && y <= 92 * u + 8 * u) {
            t.type = T_BTN; t.btn = (int) Math.min(7, x / bw); flashBtn = t.btn;
            return;
        }
        if (page == PAGE_SETUP) { t.type = T_NONE; setupTap(x, y); return; }
        if (bendR.contains(x, y) || (!bendR.isEmpty() && inStrip(bendR, x, y))) { t.type = T_BEND; strip(t, y); return; }
        if (!modR.isEmpty() && inStrip(modR, x, y)) {
            // grab the slider where it is: dragging moves it from its current position, no jump
            t.type = T_MOD; modGrabY = y; modGrabVal = modVals[modCc]; return;
        }
        int n = hitKey(x, y, depth);
        if (n >= 0) { t.type = T_KEY; t.note = n; press(n, velocityFor(depth[0])); return; }
        t.type = T_NONE;
    }

    boolean inStrip(RectF s, float x, float y) { return x >= s.left - 4 * u && x <= s.right + 4 * u && y >= s.top - 8 * u && y <= s.bottom + 18 * u; }

    void strip(Touch t, float y) {
        if (t.type == T_BEND) {
            float mid = bendR.centerY(), half = bendR.height() / 2;
            int v = Math.round(Math.max(-1f, Math.min(1f, (mid - y) / half)) * 8191);
            if (v != bendVal) { bendVal = v; midi.bend(soundingCh, v); }
        } else {
            int v = Math.round(Math.max(0f, Math.min(127f, modGrabVal + (modGrabY - y) / modR.height() * 127f)));
            if (v != modVals[modCc]) { modVals[modCc] = v; midi.cc(soundingCh, MOD_CCS[modCc], v); }
        }
    }

    void move(int id, float x, float y) {
        Touch t = touches.get(id);
        if (t == null) return;
        if (t.type == T_BEND || t.type == T_MOD) { strip(t, y); return; }
        if (t.type == T_KEY) {
            int n = hitKey(x, y, depth);
            if (n != t.note) {   // glissando
                release(t.note);
                t.note = n;
                if (n >= 0) press(n, velocityFor(depth[0]));
            }
        }
    }

    void up(int id, float x, float y) {
        Touch t = touches.get(id);
        if (t == null) return;
        touches.remove(id);
        if (t.type == T_KEY) release(t.note);
        else if (t.type == T_BEND) { bendVal = 0; midi.bend(soundingCh, 0); }
        else if (t.type == T_MOD) save();
        else if (t.type == T_BTN) {
            flashBtn = -1;
            if (x >= 0 && (int) Math.min(7, x / bw) == t.btn && y <= 110 * u) button(t.btn);
        }
    }

    void button(int b) {
        if (page == PAGE_SETUP) {
            if (b == 7) { page = PAGE_PLAY; save(); relayout(); return; }
            setupSel = b;
            return;
        }
        switch (b) {
            case 0: if (baseOct > -1) { allNotesOff(); baseOct--; relayout(); save(); } break;
            case 1: if (baseOct + (keysMode == 4 ? 1 : 0) + (KEYS_WHITE[keysMode] - 1) / 7 < 8) { allNotesOff(); baseOct++; relayout(); save(); } break;
            case 2: popup = POP_VEL; break;
            case 3: popup = POP_CHAN; break;
            case 4: hold = !hold; if (!hold) releaseLatched(); break;
            case 5: popup = POP_SCALE; break;
            case 6: allNotesOff(); midi.panic(); break;
            case 7: popup = POP_NONE; page = PAGE_SETUP; break;
        }
    }

    // popups ------------------------------------------------------------
    float popTop() { return 96 * u; }
    float itemH() { return 26 * u; }

    void popupTap(float x, float y) {
        int col = (int) Math.min(7, x / bw);
        int item = (int) Math.floor((y - popTop() - 6 * u) / itemH());
        if (popup == POP_VEL && col == 2 && item >= 0 && item <= VEL_FIXED.length) {
            if (item == 0) velMode = 1; else { velMode = 0; velFixed = VEL_FIXED[item - 1]; }
            popup = POP_NONE; save(); return;
        }
        if (popup == POP_CHAN && col == 3 && item >= 0 && item < 16) {
            if (item != channel) { allNotesOff(); channel = item; soundingCh = item; }
            popup = POP_NONE; save(); return;
        }
        if (popup == POP_SCALE) {
            if (col == 4 && item >= 0 && item < 2) { scaleEdit = item; return; }
            if (col == 5 && item >= 0 && item < 12) {
                if (scaleEdit == 0) { scaleRoot = item; if (scaleMode == 0) scaleMode = 2; }
                else { scale2Root = item; if (scale2Mode == 0) scale2Mode = 2; }
                save(); return;
            }
            if (col == 6 && item >= 0 && item < MODE_NAMES.length) {
                if (scaleEdit == 0) scaleMode = item; else scale2Mode = item;
                popup = POP_NONE; save(); return;
            }
        }
        popup = POP_NONE;   // tap outside closes
    }

    // setup ------------------------------------------------------------
    float setupItemTop() { return 110 * u; }
    float setupItemH() { return 34 * u; }

    List<String> outputItems() {
        List<String> l = new ArrayList<>();
        l.add("Auto");
        for (MidiDeviceInfo i : midi.outputs()) { String n = MidiOut.nameOf(i); if (!l.contains(n)) l.add(n); }
        l.add("None");
        return l;
    }

    int outputSel(List<String> items) {
        String w = midi.wanted();
        if (w == null) return 0;
        if (w.isEmpty()) return items.size() - 1;
        int i = items.indexOf(w);
        return i < 0 ? 0 : i;
    }

    void setupTap(float x, float y) {
        int col = (int) Math.min(7, x / bw);
        int item = (int) Math.floor((y - setupItemTop()) / setupItemH());
        if (item < 0) return;
        setupSel = col;
        switch (col) {
            case 0: {
                List<String> it = outputItems();
                if (item >= it.size()) return;
                allNotesOff();
                if (item == 0) midi.choose(null);
                else if (item == it.size() - 1) midi.choose("");
                else midi.choose(it.get(item));
                break;
            }
            case 1: if (item < KEYS_NAMES.length) { allNotesOff(); keysMode = item; clampOct(); relayout(); } break;
            case 2: if (item < 2) velMode = item; break;
            case 3: if (item < CURVES.length) curve = item; break;
            case 4: if (item < NAME_MODES.length) names = item; break;
            case 5: if (item < MOD_CCS.length) modCc = item; break;
            case 6: if (item < STRIPS.length) { strips = item; relayout(); } break;
            default: return;
        }
        save();
    }

    void clampOct() {
        while (baseOct > -1 && baseOct + (keysMode == 4 ? 1 : 0) + (KEYS_WHITE[keysMode] - 1) / 7 > 8) baseOct--;
    }

    // ---------------------------------------------------------------- drawing
    void text(Canvas c, String s, float x, float y, float size, int col, Paint.Align al, boolean b) {
        tp.setTypeface(b ? bold : regular);
        tp.setTextSize(size * u);
        tp.setColor(col);
        tp.setTextAlign(al);
        Paint.FontMetrics fm = tp.getFontMetrics();
        c.drawText(s, x, y - (fm.ascent + fm.descent) / 2, tp);
    }

    String fit(String s, float size, float maxW) {
        tp.setTypeface(regular); tp.setTextSize(size * u);
        return TextUtils.ellipsize(s, tp, maxW, TextUtils.TruncateAt.END).toString();
    }

    void fill(Canvas c, float x0, float y0, float x1, float y1, int col, float rx) {
        p.setStyle(Paint.Style.FILL); p.setColor(col);
        r.set(x0, y0, x1, y1);
        if (rx > 0) c.drawRoundRect(r, rx, rx, p); else c.drawRect(r, p);
    }

    void stroke(Canvas c, float x0, float y0, float x1, float y1, int col, float w, float rx) {
        p.setStyle(Paint.Style.STROKE); p.setColor(col); p.setStrokeWidth(w);
        r.set(x0, y0, x1, y1);
        if (rx > 0) c.drawRoundRect(r, rx, rx, p); else c.drawRect(r, p);
    }

    void frame(Canvas c, float x0, float y0, float x1, float y1) { stroke(c, x0, y0, x1, y1, RED, 2 * u, 0); }

    void titleBar(Canvas c, String left, String right, int rightCol) {
        text(c, left, 12 * u, 16 * u, 17, WHITE, Paint.Align.LEFT, true);
        text(c, right, W - 12 * u, 16 * u, 15, rightCol, Paint.Align.RIGHT, true);
        p.setStyle(Paint.Style.FILL); p.setColor(G22);
        c.drawRect(0, 32 * u, W, 32 * u + Math.max(1, u), p);
    }

    void buttons(Canvas c, String[][] items, int sel) {
        float y = 34 * u;
        for (int i = 0; i < 8; i++) {
            float x0 = i * bw + 3 * u, x1 = (i + 1) * bw - 3 * u;
            fill(c, x0, y, x1, y + 58 * u, flashBtn == i ? 0xFF1C1C1C : BTN, 0);
            text(c, items[i][0], i * bw + bw / 2, y + 19 * u, 15, WHITE, Paint.Align.CENTER, true);
            text(c, fit(items[i][1], 15, bw - 16 * u), i * bw + bw / 2, y + 41 * u, 15, ACT, Paint.Align.CENTER, false);
        }
        if (sel >= 0) frame(c, sel * bw + 3 * u, y, (sel + 1) * bw - 3 * u, y + 58 * u);
    }

    @Override protected void onDraw(Canvas c) {
        if (rows.isEmpty()) relayout();
        c.drawColor(BLACK);
        if (page == PAGE_SETUP) { drawSetup(c); return; }
        String conn = midi.connectedName();
        String status = (conn != null ? midi.connectedType() + "  " + conn : (midi.available() ? "No MIDI device" : "No MIDI on this phone"))
                + "   Ch " + (channel + 1) + "   " + noteName(lowNote()) + "-" + noteName(highNote());
        titleBar(c, "Snake Leg Keys", status, conn != null ? ACT : RED);
        String velStr = velMode == 1 ? "Touch" : String.valueOf(velFixed);
        String s1 = scaleMode == 0 ? "Off" : NAMES[scaleRoot] + " " + MODE_SHORT[scaleMode];
        String scaleStr = scale2Mode == 0 ? s1 : s1 + "/" + NAMES[scale2Root] + " " + MODE_SHORT[scale2Mode];
        int sel = popup == POP_VEL ? 2 : popup == POP_CHAN ? 3 : popup == POP_SCALE ? 5 : -1;
        buttons(c, new String[][]{
                {"Oct -", baseOct > -1 ? "C" + (baseOct - 1) : ""},
                {"Oct +", "C" + (baseOct + 1)},
                {"Velocity", velStr}, {"Channel", String.valueOf(channel + 1)},
                {"Hold", hold ? "On" : "Off"}, {"Scale", scaleStr}, {"Panic", ""}, {"Setup", ""}}, sel);
        if (hold) frame(c, 4 * bw + 3 * u, 34 * u, 5 * bw - 3 * u, 92 * u);
        drawStrips(c);
        for (Row rw : rows) drawRow(c, rw);
        if (popup != POP_NONE) drawPopup(c);
    }

    void drawStrips(Canvas c) {
        if (!bendR.isEmpty()) {
            fill(c, bendR.left, bendR.top, bendR.right, bendR.bottom, WELL, 0);
            float mid = bendR.centerY();
            fill(c, bendR.left, mid, bendR.right, mid + Math.max(1, u), G57, 0);
            float t = mid - (bendVal / 8191f) * bendR.height() / 2;
            if (bendVal != 0) fill(c, bendR.left + 4 * u, Math.min(t, mid), bendR.right - 4 * u, Math.max(t, mid), ACT, 0);
            text(c, "Bend", bendR.centerX(), bendR.bottom + 12 * u, 12, DIM, Paint.Align.CENTER, false);
        }
        if (!modR.isEmpty()) {
            fill(c, modR.left, modR.top, modR.right, modR.bottom, WELL, 0);
            int modVal = modVals[modCc];
            float h = modR.height() * modVal / 127f;
            if (modVal > 0) fill(c, modR.left + 4 * u, modR.bottom - h, modR.right - 4 * u, modR.bottom, ACT, 0);
            text(c, "Mod", modR.centerX(), modR.bottom + 12 * u, 12, DIM, Paint.Align.CENTER, false);
        }
    }

    void drawRow(Canvas c, Row rw) {
        float kw = (rw.x1 - rw.x0) / rw.nWhite, bh = (rw.y1 - rw.y0) * 0.6f, bwid = kw * 0.62f;
        boolean sc = scaleMode != 0;
        float rx = 3 * u;
        for (int i = 0; i < rw.nWhite; i++) {
            int pc = WHITE_PC[i % 7], n = rw.startNote + (i / 7) * 12 + pc, o = n / 12 - 1;
            float kx = rw.x0 + i * kw;
            boolean on = sounding(n);
            fill(c, kx + 1.5f * u, rw.y0, kx + kw - 1.5f * u, rw.y1, on ? RED : (inScale(pc) ? ACT : OUTSCALE), rx);
            if (sc && pc == scaleRoot && !on)
                stroke(c, kx + kw / 2 - 7 * u, rw.y1 - 46 * u, kx + kw / 2 + 7 * u, rw.y1 - 32 * u, RED, 2 * u, 0);
            if (!on) scale2Mark(c, pc, kx + kw / 2, rw.y1 - 66 * u, inScale(pc) ? G57 : ACT);
            if (names == 2 || (names == 1 && pc == 0))
                text(c, NAMES[pc] + o, kx + kw / 2, rw.y1 - 16 * u, kw < 50 * u ? 11 : 13, on ? WHITE : 0xFF111111, Paint.Align.CENTER, true);
        }
        for (int i = 0; i < rw.nWhite - 1; i++) {
            int pc = WHITE_PC[i % 7];
            if (pc == 4 || pc == 11) continue;
            int bpc = pc + 1, n = rw.startNote + (i / 7) * 12 + bpc;
            float bx = rw.x0 + (i + 1) * kw - bwid / 2;
            boolean on = sounding(n), ins = inScale(bpc);
            fill(c, bx, rw.y0, bx + bwid, rw.y0 + bh, on ? RED : (ins ? BKEY : WELL), 2 * u);
            stroke(c, bx, rw.y0, bx + bwid, rw.y0 + bh, ins ? G57 : INACT, 1.5f * u, 2 * u);
            if (sc && bpc == scaleRoot && !on)
                stroke(c, bx + bwid / 2 - 6 * u, rw.y0 + bh - 30 * u, bx + bwid / 2 + 6 * u, rw.y0 + bh - 18 * u, RED, 2 * u, 0);
            if (!on) scale2Mark(c, bpc, bx + bwid / 2, rw.y0 + bh - 50 * u, ACT);
        }
    }

    /** Scale 2: a dot on its notes, a red ring on its root. */
    void scale2Mark(Canvas c, int pc, float cx, float cy, int col) {
        if (!inScale2(pc)) return;
        p.setStyle(Paint.Style.FILL); p.setColor(col);
        c.drawCircle(cx, cy, 5 * u, p);
        if (pc == scale2Root) {
            p.setStyle(Paint.Style.STROKE); p.setColor(RED); p.setStrokeWidth(2 * u);
            c.drawCircle(cx, cy, 9 * u, p);
        }
    }

    void listColumn(Canvas c, int col, String[] items, int sel, float y0, float ih, float size) {
        float x0 = col * bw + 3 * u, x1 = (col + 1) * bw - 3 * u;
        fill(c, x0, y0, x1, y0 + items.length * ih + 10 * u, BLACK, 0);
        stroke(c, x0, y0, x1, y0 + items.length * ih + 10 * u, G57, Math.max(1, u), 0);
        for (int i = 0; i < items.length; i++) {
            float yy = y0 + 6 * u + i * ih;
            boolean on = i == sel;
            text(c, items[i], (x0 + x1) / 2, yy + ih / 2 - u, size, on ? ACT : DIM, Paint.Align.CENTER, on);
            if (on) stroke(c, x0 + 8 * u, yy, x1 - 8 * u, yy + ih - 2 * u, ACT, 1.5f * u, 0);
        }
    }

    void drawPopup(Canvas c) {
        float y0 = popTop(), ih = itemH();
        if (popup == POP_VEL) {
            String[] it = new String[VEL_FIXED.length + 1];
            it[0] = "Touch";
            int sel = velMode == 1 ? 0 : -1;
            for (int i = 0; i < VEL_FIXED.length; i++) { it[i + 1] = String.valueOf(VEL_FIXED[i]); if (velMode == 0 && VEL_FIXED[i] == velFixed) sel = i + 1; }
            listColumn(c, 2, it, sel, y0, ih, 14);
        } else if (popup == POP_CHAN) {
            String[] it = new String[16];
            for (int i = 0; i < 16; i++) it[i] = "Ch " + (i + 1);
            listColumn(c, 3, it, channel, y0, ih, 14);
        } else if (popup == POP_SCALE) {
            listColumn(c, 4, new String[]{"Scale 1", scale2Mode == 0 ? "Scale 2 Off" : "Scale 2"}, scaleEdit, y0, ih, 14);
            listColumn(c, 5, NAMES, scaleEdit == 0 ? scaleRoot : scale2Root, y0, ih, 14);
            listColumn(c, 6, MODE_NAMES, scaleEdit == 0 ? scaleMode : scale2Mode, y0, ih, 14);
        }
    }

    void setupList(Canvas c, int col, List<String> items, int sel) {
        float y0 = setupItemTop(), ih = setupItemH();
        for (int i = 0; i < items.size(); i++) {
            float yy = y0 + i * ih;
            boolean on = i == sel;
            String s = fit(items.get(i), 15, bw - 28 * u);
            text(c, s, col * bw + bw / 2, yy + 14 * u, 15, on ? ACT : DIM, Paint.Align.CENTER, on);
            if (on) stroke(c, col * bw + 10 * u, yy, (col + 1) * bw - 10 * u, yy + 28 * u, ACT, 1.5f * u, 0);
        }
    }

    static List<String> asList(String[] a) { List<String> l = new ArrayList<>(); for (String s : a) l.add(s); return l; }

    void drawSetup(Canvas c) {
        String conn = midi.connectedName();
        titleBar(c, "Setup", conn != null ? midi.connectedType() + "  " + conn + "  connected" : "No MIDI device", conn != null ? ACT : RED);
        List<String> outs = outputItems();
        int oSel = outputSel(outs);
        List<String> ccs = asList(MOD_NAMES);
        buttons(c, new String[][]{
                {"Output", oSel == 0 && conn != null ? conn : outs.get(oSel)},
                {"Keys", KEYS_NAMES[keysMode]}, {"Vel Mode", velMode == 1 ? "Touch Y" : "Fixed"},
                {"Vel Curve", CURVES[curve]}, {"Names", NAME_MODES[names]}, {"Mod CC", ccs.get(modCc)},
                {"Strips", STRIPS[strips]}, {"Back", ""}}, setupSel);
        setupList(c, 0, outs, oSel);
        setupList(c, 1, asList(KEYS_NAMES), keysMode);
        setupList(c, 2, asList(new String[]{"Fixed", "Touch Y"}), velMode);
        setupList(c, 3, asList(CURVES), curve);
        setupList(c, 4, asList(NAME_MODES), names);
        setupList(c, 5, ccs, modCc);
        setupList(c, 6, asList(STRIPS), strips);
        float ly = H - 100 * u;
        fill(c, 0, ly, W, ly + Math.max(1, u), G22, 0);
        text(c, "Plug the Tracker into the phone with a USB OTG adapter. It shows up here on its own.", 12 * u, ly + 26 * u, 14, DIM, Paint.Align.LEFT, false);
        text(c, "Tracker: Config > MIDI > CC In = USB. Mod changes the selected instrument. Snake Leg Keys 1.3", 12 * u, ly + 54 * u, 14, G57, Paint.Align.LEFT, false);
    }
}
