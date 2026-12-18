package com.skyrecom.le;

import android.content.Context;
import android.hardware.input.InputManager;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.util.SparseArray;
import android.util.SparseIntArray;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;

import java.util.ArrayList;
import java.util.HashSet;
import java.util.List;
import java.util.Set;
import java.util.concurrent.CopyOnWriteArraySet;

/**
 * Canonical Single-Source-of-Truth Physical Controller Manager for SKYRECOM LE.
 *
 * Shared by Launcher (MainActivity), Game (SkyrimSDLActivity), VirtualGamepadView,
 * and InGameSettingsDrawer. Keeps Android InputManager devices synchronized directly
 * with native input.c (s_phys[] -> XInputGetState(0)) with zero USB permission dialogs.
 */
public final class PhysicalControllerManager {

    public static native void nativeConnect(int devId, String name, int vid, int pid, boolean isPs, boolean isNin);
    public static native void nativeDisconnect(int devId);
    public static native void nativeButton(int devId, int logicalSlot, boolean pressed);
    public static native void nativeAxesBatch(int devId, int lx, int ly, int rx, int ry, int lt, int rt, int trigMask);
    public static native String nativeGetNativeSlotsSummary();
    public static native int[] nativePollXInputState();
    public static native int nativeGetSessionGen();

    public static final class NativeSlotInfo {
        public final int slot;
        public final int devId;
        public final boolean isPrimary;
        public final int theme; /* 0=xbox, 1=ps, 2=nintendo */
        public final String name;

        public NativeSlotInfo(int slot, int devId, boolean isPrimary, int theme, String name) {
            this.slot = slot;
            this.devId = devId;
            this.isPrimary = isPrimary;
            this.theme = theme;
            this.name = name;
        }
    }

    public static final class PadAxisState {
        public final int devId;
        public final String name;
        public final int vendorId;
        public final int productId;
        public final boolean isPs;
        public final boolean isUnmappedDs4;
        public final boolean isNin;
        public final int sources;
        public final boolean hasDetectedAxes;
        public final int rxAxis;
        public final int ryAxis;
        public final int ltAxis;
        public final int rtAxis;
        public final boolean ltCanBeSigned;
        public final boolean rtCanBeSigned;
        boolean ltObservedNegative;
        boolean rtObservedNegative;
        boolean hatUp, hatDown, hatLeft, hatRight;
        boolean digitalL2Down, digitalR2Down;

        PadAxisState(InputDevice dev) {
            this.devId = dev.getId();
            this.name = dev.getName() != null ? dev.getName().trim() : "Android Gamepad";
            this.vendorId = dev.getVendorId();
            this.productId = dev.getProductId();
            this.isPs = PhysicalGamepadMapper.isPlayStationDevice(vendorId, name);
            this.isUnmappedDs4 = PhysicalGamepadMapper.isUnmappedDs4Layout(dev, this.isPs);
            this.isNin = PhysicalGamepadMapper.isNintendoDevice(vendorId, name);
            this.sources = dev.getSources();

            /* Use dev.getMotionRange(axis) WITHOUT strict SOURCE_JOYSTICK filter so D-Input,
             * Bluetooth HID, and telescopic controllers reporting non-standard sources work! */
            InputDevice.MotionRange rZ  = dev.getMotionRange(MotionEvent.AXIS_Z);
            InputDevice.MotionRange rRZ = dev.getMotionRange(MotionEvent.AXIS_RZ);
            InputDevice.MotionRange rRX = dev.getMotionRange(MotionEvent.AXIS_RX);
            InputDevice.MotionRange rRY = dev.getMotionRange(MotionEvent.AXIS_RY);
            InputDevice.MotionRange rLT = dev.getMotionRange(MotionEvent.AXIS_LTRIGGER);
            InputDevice.MotionRange rRT = dev.getMotionRange(MotionEvent.AXIS_RTRIGGER);
            InputDevice.MotionRange rBK = dev.getMotionRange(MotionEvent.AXIS_BRAKE);
            InputDevice.MotionRange rGS = dev.getMotionRange(MotionEvent.AXIS_GAS);

            boolean hasStandardTriggers = (rLT != null || rBK != null || rRT != null || rGS != null);

            /* Detect right stick:
             * - Standard Android (Xbox, PS4/PS5, Switch, 8BitDo, GameSir): AXIS_Z + AXIS_RZ
             * - Some DirectInput/OTG pads: AXIS_RX + AXIS_RY (with Z/RZ absent or used for triggers) */
            boolean zLooksLikeTrigger = (rZ != null && rZ.getMin() >= -0.05f && rZ.getMax() > 0.5f);
            boolean rzLooksLikeTrigger = (rRZ != null && rRZ.getMin() >= -0.05f && rRZ.getMax() > 0.5f);

            if (rRX != null && rRY != null && (!hasStandardTriggers && (zLooksLikeTrigger || rzLooksLikeTrigger))) {
                this.rxAxis = MotionEvent.AXIS_RX;
                this.ryAxis = MotionEvent.AXIS_RY;
                this.hasDetectedAxes = true;
            } else if (rZ != null && rRZ != null) {
                this.rxAxis = MotionEvent.AXIS_Z;
                this.ryAxis = MotionEvent.AXIS_RZ;
                this.hasDetectedAxes = true;
            } else if (rRX != null && rRY != null) {
                this.rxAxis = MotionEvent.AXIS_RX;
                this.ryAxis = MotionEvent.AXIS_RY;
                this.hasDetectedAxes = true;
            } else if (rZ != null || rRZ != null || rRX != null || rRY != null) {
                this.rxAxis = (rZ != null) ? MotionEvent.AXIS_Z : MotionEvent.AXIS_RX;
                this.ryAxis = (rRZ != null) ? MotionEvent.AXIS_RZ : MotionEvent.AXIS_RY;
                this.hasDetectedAxes = true;
            } else {
                /* Bluetooth HID pads (e.g. DualShock 4 Touchpad attaching 100-400ms before
                 * EventHub merges the Gamepad/Joystick node) initially report zero joystick ranges.
                 * Default to standard Android Z/RZ right stick and mark hasDetectedAxes=false so
                 * onInputDeviceChanged / syncNow / first MotionEvent rebuilds exact axes once merged! */
                this.rxAxis = MotionEvent.AXIS_Z;
                this.ryAxis = MotionEvent.AXIS_RZ;
                this.hasDetectedAxes = false;
            }

            if (rLT != null) {
                this.ltAxis = MotionEvent.AXIS_LTRIGGER;
                this.ltCanBeSigned = rLT.getMin() < -0.5f;
            } else if (rBK != null) {
                this.ltAxis = MotionEvent.AXIS_BRAKE;
                this.ltCanBeSigned = rBK.getMin() < -0.5f;
            } else if (!hasStandardTriggers && rRX != null && this.rxAxis == MotionEvent.AXIS_Z) {
                this.ltAxis = MotionEvent.AXIS_RX;
                this.ltCanBeSigned = rRX.getMin() < -0.5f;
            } else if (!hasStandardTriggers && rZ != null && this.rxAxis == MotionEvent.AXIS_RX) {
                this.ltAxis = MotionEvent.AXIS_Z;
                this.ltCanBeSigned = rZ.getMin() < -0.5f;
            } else {
                this.ltAxis = -1;
                this.ltCanBeSigned = false;
            }

            if (rRT != null) {
                this.rtAxis = MotionEvent.AXIS_RTRIGGER;
                this.rtCanBeSigned = rRT.getMin() < -0.5f;
            } else if (rGS != null) {
                this.rtAxis = MotionEvent.AXIS_GAS;
                this.rtCanBeSigned = rGS.getMin() < -0.5f;
            } else if (!hasStandardTriggers && rRY != null && this.ryAxis == MotionEvent.AXIS_RZ) {
                this.rtAxis = MotionEvent.AXIS_RY;
                this.rtCanBeSigned = rRY.getMin() < -0.5f;
            } else if (!hasStandardTriggers && rRZ != null && this.ryAxis == MotionEvent.AXIS_RY) {
                this.rtAxis = MotionEvent.AXIS_RZ;
                this.rtCanBeSigned = rRZ.getMin() < -0.5f;
            } else {
                this.rtAxis = -1;
                this.rtCanBeSigned = false;
            }
        }
    }

    private static final PhysicalControllerManager INSTANCE = new PhysicalControllerManager();

    public static PhysicalControllerManager getInstance() {
        return INSTANCE;
    }

    private final Object lock = new Object();
    private final SparseArray<PadAxisState> activePads = new SparseArray<>();
    /* Maps sibling InputDevice IDs (e.g. split BT button node + stick node sharing descriptor)
     * to the single canonical primary devId registered in native input.c! */
    private final SparseIntArray aliasToPrimaryId = new SparseIntArray();
    /* Devices dynamically promoted upon sending real gamepad scanCodes/buttons/stick axes */
    private final Set<Integer> promotedGamepadIds = new HashSet<>();
    private final CopyOnWriteArraySet<Runnable> changeListeners = new CopyOnWriteArraySet<>();
    private final Handler mainHandler = new Handler(Looper.getMainLooper());

    private InputManager inputManager;
    private boolean listenerRegistered = false;
    private int lastKnownSessionGen = -1;

    private final InputManager.InputDeviceListener deviceListener = new InputManager.InputDeviceListener() {
        @Override public void onInputDeviceAdded(int deviceId) {
            syncNow(null);
            /* Bluetooth HID controllers (e.g. PS4 clones) sometimes finalize axes/keymaps 100-400ms after attach */
            mainHandler.postDelayed(() -> syncNow(null), 400L);
        }
        @Override public void onInputDeviceRemoved(int deviceId) {
            synchronized (lock) { promotedGamepadIds.remove(deviceId); }
            disconnectById(deviceId);
            syncNow(null);
        }
        @Override public void onInputDeviceChanged(int deviceId) {
            /* Rebuild cached axis ranges whenever Android EventHub merges sub-nodes (e.g. DS4 Touchpad + Gamepad) */
            synchronized (lock) {
                int cid = aliasToPrimaryId.get(deviceId, deviceId);
                activePads.remove(deviceId);
                if (cid != deviceId) activePads.remove(cid);
            }
            syncNow(null);
        }
    };

    private PhysicalControllerManager() {}

    /** Initializes InputManager listener once (safe to call from MainActivity & SkyrimSDLActivity). */
    public void ensureStarted(Context ctx) {
        if (ctx != null) {
            Context appCtx = ctx.getApplicationContext();
            synchronized (lock) {
                if (!listenerRegistered) {
                    inputManager = (InputManager) appCtx.getSystemService(Context.INPUT_SERVICE);
                    if (inputManager != null) {
                        try {
                            inputManager.registerInputDeviceListener(deviceListener, mainHandler);
                            listenerRegistered = true;
                        } catch (Throwable ignored) {}
                    }
                }
            }
            PhysicalGamepadMapper.applyToNative(appCtx);
        }
        syncNow(ctx);
    }

    public void addChangeListener(Runnable listener) {
        if (listener != null) changeListeners.add(listener);
    }

    public void removeChangeListener(Runnable listener) {
        if (listener != null) changeListeners.remove(listener);
    }

    private void notifyListeners() {
        mainHandler.post(() -> {
            for (Runnable r : changeListeners) {
                try { r.run(); } catch (Throwable ignored) {}
            }
        });
    }

    /** Returns true if devId was dynamically promoted via live gamepad events. */
    public boolean isPromotedDevice(int devId) {
        synchronized (lock) {
            return promotedGamepadIds.contains(devId);
        }
    }

    /** Returns a snapshot of dynamically promoted device IDs. */
    public List<Integer> getPromotedDeviceIds() {
        synchronized (lock) {
            return new ArrayList<>(promotedGamepadIds);
        }
    }

    /** Returns true if dev is detected by static rules OR was dynamically promoted via live gamepad events. */
    public boolean isAcceptedGamepad(InputDevice dev) {
        if (dev == null || dev.isVirtual()) return false;
        if (PhysicalGamepadMapper.isRealPhysicalGamepad(dev)) return true;
        return isPromotedDevice(dev.getId());
    }

    /** Rebuilds the sibling-node alias table (same descriptor -> same primary devId) so split BT nodes merge cleanly. */
    private void rebuildAliasMapLocked(List<PhysicalGamepadMapper.ControllerInfo> liveList) {
        aliasToPrimaryId.clear();
        java.util.HashMap<String, Integer> descToPrimary = new java.util.HashMap<>();
        for (PhysicalGamepadMapper.ControllerInfo ci : liveList) {
            InputDevice d = InputDevice.getDevice(ci.deviceId);
            if (d == null) continue;
            String desc = d.getDescriptor();
            if (desc != null && !desc.isEmpty()) {
                descToPrimary.put(desc, ci.deviceId);
            }
            aliasToPrimaryId.put(ci.deviceId, ci.deviceId);
        }
        int[] allIds = InputDevice.getDeviceIds();
        if (allIds != null) {
            for (int id : allIds) {
                InputDevice d = InputDevice.getDevice(id);
                if (d == null || d.isVirtual()) continue;
                String desc = d.getDescriptor();
                if (desc != null && !desc.isEmpty()) {
                    Integer prim = descToPrimary.get(desc);
                    if (prim != null) {
                        aliasToPrimaryId.put(id, prim);
                    }
                }
            }
        }
    }

    private int resolveCanonicalDevIdLocked(InputDevice dev) {
        int id = dev.getId();
        int mapped = aliasToPrimaryId.get(id, -1);
        return (mapped >= 0) ? mapped : id;
    }

    /** Returns all detected physical controllers, including any dynamically promoted live devices. */
    public List<PhysicalGamepadMapper.ControllerInfo> listAllAcceptedControllers() {
        List<PhysicalGamepadMapper.ControllerInfo> liveList = new ArrayList<>(PhysicalGamepadMapper.listPhysicalControllers());
        Set<Integer> liveIds = new HashSet<>();
        for (PhysicalGamepadMapper.ControllerInfo ci : liveList) {
            liveIds.add(ci.deviceId);
        }
        synchronized (lock) {
            for (int pid : new ArrayList<>(promotedGamepadIds)) {
                InputDevice d = InputDevice.getDevice(pid);
                if (d == null) {
                    promotedGamepadIds.remove(pid);
                    continue;
                }
                if (!liveIds.contains(pid)) {
                    String nm = d.getName() != null ? d.getName().trim() : "Android Gamepad";
                    liveList.add(new PhysicalGamepadMapper.ControllerInfo(
                        pid, nm, d.getVendorId(), d.getProductId(),
                        PhysicalGamepadMapper.makeStableKey(d),
                        PhysicalGamepadMapper.describeControllerType(d)));
                    liveIds.add(pid);
                }
            }
        }
        return liveList;
    }

    /**
     * Reconciles Android InputManager devices with native input.c s_phys[].
     * Guarantees Java and Native are 100% in sync (never leaving stale Java entries
     * when native was restarted or re-initialized).
     */
    public void syncNow(Context ctx) {
        if (ctx != null) {
            PhysicalGamepadMapper.applyToNative(ctx.getApplicationContext());
        }
        List<PhysicalGamepadMapper.ControllerInfo> liveList = listAllAcceptedControllers();
        Set<Integer> liveIds = new HashSet<>();
        for (PhysicalGamepadMapper.ControllerInfo ci : liveList) {
            liveIds.add(ci.deviceId);
        }

        /* Query which deviceIds are actually registered in native input.c right now */
        Set<Integer> nativeIds = new HashSet<>();
        for (NativeSlotInfo ns : getNativeConnectedControllers()) {
            nativeIds.add(ns.devId);
        }
        int curGen = safeGetSessionGen();
        boolean changed = false;

        synchronized (lock) {
            rebuildAliasMapLocked(liveList);
            if (curGen != lastKnownSessionGen) {
                lastKnownSessionGen = curGen;
            }
            for (PhysicalGamepadMapper.ControllerInfo ci : liveList) {
                int id = ci.deviceId;
                InputDevice dev = InputDevice.getDevice(id);
                if (dev == null) continue;
                PadAxisState st = activePads.get(id);
                boolean axesBecameReady = (st != null && !st.hasDetectedAxes
                    && (dev.getMotionRange(MotionEvent.AXIS_Z) != null || dev.getMotionRange(MotionEvent.AXIS_RX) != null));
                if (st == null || st.sources != dev.getSources() || axesBecameReady) {
                    boolean wasNull = (st == null);
                    st = new PadAxisState(dev);
                    activePads.put(id, st);
                    changed = true;
                    Log.i("SKYRECOM_PAD", (wasNull ? "Connected" : "Refreshed") + " physical controller id=" + id
                        + " name=\"" + st.name + "\" vid=0x" + Integer.toHexString(st.vendorId)
                        + " pid=0x" + Integer.toHexString(st.productId)
                        + " src=0x" + Integer.toHexString(dev.getSources())
                        + " rx=" + st.rxAxis + " ry=" + st.ryAxis + " axesOk=" + st.hasDetectedAxes
                        + " ps=" + st.isPs + " nin=" + st.isNin);
                }
                if (!nativeIds.contains(id & 0xFFFF)) {
                    try {
                        nativeConnect(id, st.name, st.vendorId, st.productId, st.isPs, st.isNin);
                        changed = true;
                    } catch (Throwable ignored) {}
                }
            }
            for (int i = activePads.size() - 1; i >= 0; i--) {
                int existingId = activePads.keyAt(i);
                if (!liveIds.contains(existingId)) {
                    activePads.removeAt(i);
                    try { nativeDisconnect(existingId); } catch (Throwable ignored) {}
                    changed = true;
                }
            }
            /* Also purge any stale native slot whose Android device is no longer connected */
            for (int nid : nativeIds) {
                boolean foundLive = false;
                for (int lid : liveIds) {
                    if ((lid & 0xFFFF) == nid) { foundLive = true; break; }
                }
                if (!foundLive) {
                    try { nativeDisconnect(nid); } catch (Throwable ignored) {}
                    changed = true;
                }
            }
        }
        if (changed) {
            notifyListeners();
        }
    }

    private void disconnectById(int devId) {
        boolean removed = false;
        int canonicalId = devId;
        synchronized (lock) {
            canonicalId = aliasToPrimaryId.get(devId, devId);
            if (activePads.get(canonicalId) != null) {
                activePads.remove(canonicalId);
                removed = true;
            }
            if (canonicalId != devId && activePads.get(devId) != null) {
                activePads.remove(devId);
                removed = true;
            }
        }
        try { nativeDisconnect(canonicalId); } catch (Throwable ignored) {}
        if (canonicalId != devId) {
            try { nativeDisconnect(devId); } catch (Throwable ignored) {}
        }
        if (removed) {
            notifyListeners();
        }
    }

    private PadAxisState ensureConnected(InputDevice dev) {
        if (dev == null) return null;
        boolean needsNativeConnect = false;
        PadAxisState st;
        int canonicalId;
        synchronized (lock) {
            canonicalId = resolveCanonicalDevIdLocked(dev);
            InputDevice primaryDev = (canonicalId != dev.getId()) ? InputDevice.getDevice(canonicalId) : dev;
            if (primaryDev == null) {
                primaryDev = dev;
                canonicalId = dev.getId();
            }
            int curGen = safeGetSessionGen();
            if (curGen != lastKnownSessionGen) {
                lastKnownSessionGen = curGen;
                needsNativeConnect = true;
            }
            st = activePads.get(canonicalId);
            if (st == null || st.sources != primaryDev.getSources()) {
                boolean wasNull = (st == null);
                st = new PadAxisState(primaryDev);
                activePads.put(canonicalId, st);
                if (wasNull) needsNativeConnect = true;
            }
        }
        if (needsNativeConnect) {
            try {
                nativeConnect(canonicalId, st.name, st.vendorId, st.productId, st.isPs, st.isNin);
            } catch (Throwable ignored) {}
            notifyListeners();
        }
        return st;
    }

    private static int safeGetSessionGen() {
        try { return nativeGetSessionGen(); } catch (Throwable ignored) { return 0; }
    }

    public static boolean isGamepadKeyEvent(KeyEvent event) {
        if (event == null) return false;
        int src = event.getSource();
        int kc = event.getKeyCode();
        int sc = event.getScanCode();
        if ((src & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD) return true;
        if ((src & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK) return true;
        if ((src & InputDevice.SOURCE_CLASS_JOYSTICK) == InputDevice.SOURCE_CLASS_JOYSTICK) return true;
        if (KeyEvent.isGamepadButton(kc)) return true;
        if (PhysicalGamepadMapper.isLinuxGamepadScanCode(sc)) return true;
        if ((src & InputDevice.SOURCE_DPAD) == InputDevice.SOURCE_DPAD) {
            return kc == KeyEvent.KEYCODE_DPAD_UP || kc == KeyEvent.KEYCODE_DPAD_DOWN
                || kc == KeyEvent.KEYCODE_DPAD_LEFT || kc == KeyEvent.KEYCODE_DPAD_RIGHT
                || kc == KeyEvent.KEYCODE_DPAD_CENTER;
        }
        return false;
    }

    /**
     * Handles a physical controller KeyEvent and feeds it straight into native input.c.
     * Supports standard Android KeyCodes AND raw Linux evdev scanCodes (for PS4/Bluetooth clones
     * whose OEM Android ROM maps buttons to KEYCODE_UNKNOWN / SOURCE_KEYBOARD).
     * Returns true if the event was consumed as a physical controller button.
     */
    public boolean handleKeyEvent(KeyEvent event) {
        if (event == null) return false;
        InputDevice dev = event.getDevice();
        if (dev == null && event.getDeviceId() > 0) {
            dev = InputDevice.getDevice(event.getDeviceId());
        }
        if (dev == null || dev.isVirtual()) return false;

        int kc = event.getKeyCode();
        int sc = event.getScanCode();
        boolean isScanCodePad = PhysicalGamepadMapper.isLinuxGamepadScanCode(sc);
        boolean isExplicitGamepadKey = KeyEvent.isGamepadButton(kc) || isScanCodePad;

        boolean accepted = isAcceptedGamepad(dev);
        if (!accepted) {
            /* Dynamic promotion: if an unknown external Bluetooth/USB device actually sends a
             * hardware gamepad keyCode or Linux BTN_GAMEPAD/BTN_JOYSTICK scanCode, adopt it live! */
            if (isExplicitGamepadKey) {
                synchronized (lock) { promotedGamepadIds.add(dev.getId()); }
                accepted = true;
            } else {
                return false;
            }
        }

        boolean isDpadOrNav = (kc == KeyEvent.KEYCODE_BACK || kc == KeyEvent.KEYCODE_ESCAPE
            || kc == KeyEvent.KEYCODE_MENU || kc == KeyEvent.KEYCODE_ENTER || kc == KeyEvent.KEYCODE_NUMPAD_ENTER
            || kc == KeyEvent.KEYCODE_MEDIA_RECORD || kc == KeyEvent.KEYCODE_SYSRQ
            || kc == KeyEvent.KEYCODE_SEARCH || kc == KeyEvent.KEYCODE_EXPLORER
            || kc == KeyEvent.KEYCODE_BOOKMARK || kc == KeyEvent.KEYCODE_ASSIST
            || kc == KeyEvent.KEYCODE_DPAD_UP || kc == KeyEvent.KEYCODE_DPAD_DOWN
            || kc == KeyEvent.KEYCODE_DPAD_LEFT || kc == KeyEvent.KEYCODE_DPAD_RIGHT
            || kc == KeyEvent.KEYCODE_DPAD_CENTER);
        if (!isGamepadKeyEvent(event) && !isDpadOrNav) return false;

        PadAxisState st = ensureConnected(dev);
        if (st == null) return false;
        int slot = PhysicalGamepadMapper.resolveLogicalSlot(event, st.isPs, st.isUnmappedDs4);
        if (slot < 0) return false;

        int act = event.getAction();
        if (act == KeyEvent.ACTION_DOWN || act == KeyEvent.ACTION_UP) {
            boolean down = (act == KeyEvent.ACTION_DOWN);
            if (down && event.getRepeatCount() > 0) {
                return true;
            }
            if (slot == 14) st.digitalL2Down = down;
            else if (slot == 15) st.digitalR2Down = down;
            try {
                nativeButton(st.devId, slot, down);
            } catch (Throwable ignored) {}
            return true;
        }
        return false;
    }

    private static int floatAxisToSdl16(float v) {
        if (v > 1.0f) v = 1.0f;
        if (v < -1.0f) v = -1.0f;
        return Math.round(v * 32767.0f);
    }

    private static int readTriggerSdl16(MotionEvent ev, PadAxisState st, boolean isRight) {
        int primaryAxis = isRight ? st.rtAxis : st.ltAxis;
        int altAxis = isRight ? MotionEvent.AXIS_GAS : MotionEvent.AXIS_BRAKE;
        boolean canBeSigned = isRight ? st.rtCanBeSigned : st.ltCanBeSigned;
        float raw = 0f;
        if (primaryAxis >= 0) {
            raw = ev.getAxisValue(primaryAxis);
            if (canBeSigned) {
                /* Auto-calibrate signed [-1..1] triggers: only shift (raw+1)*0.5 once negative rest
                 * is actually observed, so generic controllers advertising [-1..1] but resting at 0.0
                 * don't get stuck at 50% trigger pull! */
                if (raw < -0.15f) {
                    if (isRight) st.rtObservedNegative = true;
                    else         st.ltObservedNegative = true;
                }
                boolean useSigned = isRight ? st.rtObservedNegative : st.ltObservedNegative;
                if (useSigned) {
                    raw = (raw + 1.0f) * 0.5f;
                }
            }
        }
        if (altAxis >= 0 && altAxis != primaryAxis) {
            float alt = ev.getAxisValue(altAxis);
            if (alt > raw) raw = alt;
        }
        if (raw < 0f) raw = 0f;
        if (raw > 1f) raw = 1f;
        return Math.round(raw * 32767.0f);
    }

    /**
     * Handles a physical controller MotionEvent (sticks, triggers, HAT D-pad) and feeds it
     * straight into native input.c. Returns true if consumed.
     */
    public boolean handleGenericMotionEvent(MotionEvent ev) {
        if (ev == null || ev.getActionMasked() != MotionEvent.ACTION_MOVE) return false;
        int src = ev.getSource();
        boolean isJoyEvent = ((src & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK)
            || ((src & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD)
            || ((src & InputDevice.SOURCE_CLASS_JOYSTICK) == InputDevice.SOURCE_CLASS_JOYSTICK)
            || ((src & InputDevice.SOURCE_DPAD) == InputDevice.SOURCE_DPAD);
        if (!isJoyEvent) return false;

        InputDevice dev = ev.getDevice();
        if (dev == null && ev.getDeviceId() > 0) {
            dev = InputDevice.getDevice(ev.getDeviceId());
        }
        if (dev == null || dev.isVirtual()) return false;
        if (!isAcceptedGamepad(dev)) {
            /* Dynamic promotion for any non-touchscreen/non-mouse device delivering real joystick MotionEvents */
            boolean isTouchOrMouse = ((src & InputDevice.SOURCE_TOUCHSCREEN) == InputDevice.SOURCE_TOUCHSCREEN)
                || ((src & InputDevice.SOURCE_MOUSE) == InputDevice.SOURCE_MOUSE);
            if (!isTouchOrMouse) {
                synchronized (lock) { promotedGamepadIds.add(dev.getId()); }
            } else {
                return false;
            }
        }

        PadAxisState st = ensureConnected(dev);
        if (st == null) return false;
        int devId = st.devId;

        int lx = floatAxisToSdl16(ev.getAxisValue(MotionEvent.AXIS_X));
        int ly = floatAxisToSdl16(ev.getAxisValue(MotionEvent.AXIS_Y));
        int rx = (st.rxAxis >= 0) ? floatAxisToSdl16(ev.getAxisValue(st.rxAxis)) : 0;
        int ry = (st.ryAxis >= 0) ? floatAxisToSdl16(ev.getAxisValue(st.ryAxis)) : 0;

        int lt = 0, rt = 0, trigMask = 0;
        if (st.ltAxis >= 0 && !st.digitalL2Down) {
            lt = readTriggerSdl16(ev, st, false);
            trigMask |= 1;
        }
        if (st.rtAxis >= 0 && !st.digitalR2Down) {
            rt = readTriggerSdl16(ev, st, true);
            trigMask |= 2;
        }

        try {
            nativeAxesBatch(devId, lx, ly, rx, ry, lt, rt, trigMask);
        } catch (Throwable ignored) {}

        /* Stateful HAT D-pad tracking: only dispatch edges so stick moves NEVER clobber digital DPAD keys */
        float hx = ev.getAxisValue(MotionEvent.AXIS_HAT_X);
        float hy = ev.getAxisValue(MotionEvent.AXIS_HAT_Y);
        boolean up = hy < -0.5f;
        boolean dn = hy > 0.5f;
        boolean lf = hx < -0.5f;
        boolean rg = hx > 0.5f;
        if (up != st.hatUp) {
            st.hatUp = up;
            try { nativeButton(devId, 10, up); } catch (Throwable ignored) {}
        }
        if (dn != st.hatDown) {
            st.hatDown = dn;
            try { nativeButton(devId, 11, dn); } catch (Throwable ignored) {}
        }
        if (lf != st.hatLeft) {
            st.hatLeft = lf;
            try { nativeButton(devId, 12, lf); } catch (Throwable ignored) {}
        }
        if (rg != st.hatRight) {
            st.hatRight = rg;
            try { nativeButton(devId, 13, rg); } catch (Throwable ignored) {}
        }
        return true;
    }

    /** Releases all held physical buttons, sticks, and triggers in native input.c (e.g. when opening in-game overlay UI). */
    public void releaseAllActiveInputs() {
        List<Integer> ids = new ArrayList<>();
        synchronized (lock) {
            for (int i = 0; i < activePads.size(); i++) {
                PadAxisState st = activePads.valueAt(i);
                if (st != null) {
                    st.hatUp = st.hatDown = st.hatLeft = st.hatRight = false;
                    st.digitalL2Down = st.digitalR2Down = false;
                    ids.add(st.devId);
                }
            }
        }
        for (int devId : ids) {
            try { nativeAxesBatch(devId, 0, 0, 0, 0, 0, 0, 3); } catch (Throwable ignored) {}
            for (int slot = 0; slot < PhysicalGamepadMapper.SLOT_COUNT; slot++) {
                try { nativeButton(devId, slot, false); } catch (Throwable ignored) {}
            }
        }
    }

    /** Queries the exact connected physical controllers currently active in native input.c. */
    public List<NativeSlotInfo> getNativeConnectedControllers() {
        List<NativeSlotInfo> out = new ArrayList<>();
        String raw = "";
        try {
            String s = nativeGetNativeSlotsSummary();
            if (s != null) raw = s;
        } catch (Throwable ignored) {}
        if (raw.isEmpty()) return out;
        String[] lines = raw.split("\n");
        for (String line : lines) {
            if (line == null || line.trim().isEmpty()) continue;
            String[] p = line.split("\\|", 5);
            if (p.length < 5) continue;
            try {
                int slot = Integer.parseInt(p[0].trim());
                int devId = Integer.parseInt(p[1].trim());
                boolean prim = "1".equals(p[2].trim());
                int theme = Integer.parseInt(p[3].trim());
                String name = p[4].trim();
                out.add(new NativeSlotInfo(slot, devId, prim, theme, name));
            } catch (Throwable ignored) {}
        }
        return out;
    }

    /**
     * Polls the exact XInput User 0 state that Skyrim's XInputGetState(0) reads.
     * Returns int[9]: [physConnected, xinputOk, wButtons, lt(0..255), rt(0..255), lx, ly, rx, ry]
     */
    public int[] pollLiveXInputState() {
        try {
            int[] st = nativePollXInputState();
            if (st != null && st.length >= 9) return st;
        } catch (Throwable ignored) {}
        return new int[9];
    }

    public NativeSlotInfo getPrimaryNativeController() {
        List<NativeSlotInfo> list = getNativeConnectedControllers();
        for (NativeSlotInfo n : list) {
            if (n.isPrimary) return n;
        }
        return list.isEmpty() ? null : list.get(0);
    }
}
