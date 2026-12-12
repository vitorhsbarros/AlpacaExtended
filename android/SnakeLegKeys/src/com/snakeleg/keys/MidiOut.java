package com.snakeleg.keys;

import android.content.Context;
import android.media.midi.MidiDevice;
import android.media.midi.MidiDeviceInfo;
import android.media.midi.MidiInputPort;
import android.media.midi.MidiManager;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;

import java.io.IOException;
import java.util.ArrayList;
import java.util.List;

/**
 * Sends MIDI to one output device through Android's MIDI service.
 * A class-compliant USB device (the Tracker over an OTG adapter) shows up here on its own,
 * because the phone is the USB host.
 */
public class MidiOut {
    public interface Listener { void onMidiChanged(); }

    private final MidiManager manager;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final Listener listener;

    private MidiDevice device;
    private MidiInputPort port;
    private int openId = -1;
    private String wantedName;   // the device the user picked, "" = None, null = automatic
    private final byte[] buf = new byte[3];

    public MidiOut(Context ctx, Listener l, String wanted) {
        manager = (MidiManager) ctx.getSystemService(Context.MIDI_SERVICE);
        listener = l;
        wantedName = wanted;
        if (manager == null) return;
        manager.registerDeviceCallback(new MidiManager.DeviceCallback() {
            @Override public void onDeviceAdded(MidiDeviceInfo info) { autoConnect(); }
            @Override public void onDeviceRemoved(MidiDeviceInfo info) {
                if (info.getId() == openId) close();
                autoConnect();
            }
        }, main);
        autoConnect();
    }

    public boolean available() { return manager != null; }

    public static String nameOf(MidiDeviceInfo info) {
        Bundle p = info.getProperties();
        String n = p.getString(MidiDeviceInfo.PROPERTY_PRODUCT);
        if (n == null || n.isEmpty()) n = p.getString(MidiDeviceInfo.PROPERTY_NAME);
        if (n == null || n.isEmpty()) n = "MIDI " + info.getId();
        return n.trim();
    }

    /** Devices we can send to (they have at least one input port). */
    public List<MidiDeviceInfo> outputs() {
        List<MidiDeviceInfo> out = new ArrayList<>();
        if (manager == null) return out;
        for (MidiDeviceInfo i : manager.getDevices()) if (i.getInputPortCount() > 0) out.add(i);
        return out;
    }

    public String connectedName() {
        if (port == null) return null;
        for (MidiDeviceInfo i : outputs()) if (i.getId() == openId) return nameOf(i);
        return null;
    }

    public String connectedType() {
        for (MidiDeviceInfo i : outputs()) if (i.getId() == openId) {
            switch (i.getType()) {
                case MidiDeviceInfo.TYPE_USB: return "USB";
                case MidiDeviceInfo.TYPE_BLUETOOTH: return "BLE";
                default: return "MIDI";
            }
        }
        return "";
    }

    public String wanted() { return wantedName; }

    /** null = automatic (Tracker first, then the first USB device), "" = None. */
    public void choose(String name) {
        wantedName = name;
        close();
        autoConnect();
    }

    private void autoConnect() {
        if (manager == null || port != null || "".equals(wantedName)) { notifyChanged(); return; }
        MidiDeviceInfo pick = null;
        List<MidiDeviceInfo> outs = outputs();
        if (wantedName != null) {
            for (MidiDeviceInfo i : outs) if (nameOf(i).equals(wantedName)) { pick = i; break; }
        }
        if (pick == null) for (MidiDeviceInfo i : outs)
            if (nameOf(i).toLowerCase().contains("tracker")) { pick = i; break; }
        if (pick == null) for (MidiDeviceInfo i : outs)
            if (i.getType() == MidiDeviceInfo.TYPE_USB) { pick = i; break; }
        if (pick == null) { notifyChanged(); return; }
        final MidiDeviceInfo info = pick;
        manager.openDevice(info, new MidiManager.OnDeviceOpenedListener() {
            @Override public void onDeviceOpened(MidiDevice d) {
                if (d == null) { notifyChanged(); return; }
                MidiInputPort p = d.openInputPort(0);
                if (p == null) { try { d.close(); } catch (IOException ignored) {} notifyChanged(); return; }
                close();
                device = d; port = p; openId = info.getId();
                notifyChanged();
            }
        }, main);
    }

    private void notifyChanged() {
        if (listener == null) return;
        main.post(new Runnable() { @Override public void run() { listener.onMidiChanged(); } });
    }

    public void close() {
        try { if (port != null) port.close(); } catch (IOException ignored) {}
        try { if (device != null) device.close(); } catch (IOException ignored) {}
        port = null; device = null; openId = -1;
    }

    private void send(int status, int d1, int d2, int len) {
        if (port == null) return;
        buf[0] = (byte) status; buf[1] = (byte) (d1 & 0x7F); buf[2] = (byte) (d2 & 0x7F);
        try { port.send(buf, 0, len); } catch (IOException e) { close(); notifyChanged(); }
    }

    public void noteOn(int ch, int note, int vel) { send(0x90 | ch, note, Math.max(1, vel), 3); }
    public void noteOff(int ch, int note) { send(0x80 | ch, note, 0, 3); }
    public void cc(int ch, int num, int val) { send(0xB0 | ch, num, val, 3); }
    /** v = -8192..8191 */
    public void bend(int ch, int v) {
        int b = Math.max(0, Math.min(16383, v + 8192));
        send(0xE0 | ch, b & 0x7F, b >> 7, 3);
    }
    public void panic() {
        for (int ch = 0; ch < 16; ch++) {
            cc(ch, 64, 0); cc(ch, 123, 0); cc(ch, 120, 0);
        }
    }
}
