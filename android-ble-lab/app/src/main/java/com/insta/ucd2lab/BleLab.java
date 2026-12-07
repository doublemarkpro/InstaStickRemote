package com.insta.ucd2lab;

import android.bluetooth.BluetoothAdapter;
import android.bluetooth.BluetoothDevice;
import android.bluetooth.BluetoothGatt;
import android.bluetooth.BluetoothGattCallback;
import android.bluetooth.BluetoothGattCharacteristic;
import android.bluetooth.BluetoothGattDescriptor;
import android.bluetooth.BluetoothGattService;
import android.bluetooth.BluetoothManager;
import android.bluetooth.BluetoothProfile;
import android.bluetooth.le.BluetoothLeScanner;
import android.bluetooth.le.ScanCallback;
import android.bluetooth.le.ScanResult;
import android.bluetooth.le.ScanSettings;
import android.content.Context;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;

import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.UUID;

/** Thin, dependency-free BLE layer for the BE80/BE81/BE82 UCD2 channel. */
public class BleLab {
    public static final UUID SERVICE = UUID.fromString("0000be80-0000-1000-8000-00805f9b34fb");
    public static final UUID WRITE = UUID.fromString("0000be81-0000-1000-8000-00805f9b34fb");
    public static final UUID NOTIFY = UUID.fromString("0000be82-0000-1000-8000-00805f9b34fb");
    private static final UUID CCCD = UUID.fromString("00002902-0000-1000-8000-00805f9b34fb");

    public interface Listener {
        void onState(String state);

        void onLog(String dir, String message);

        void onFrame(Ucd2.Frame frame);

        void onGattDump(String dump);

        void onScan(List<Device> devices, boolean scanning);
    }

    public interface Reply {
        void onReply(Ucd2.Frame frame, boolean timeout);
    }

    public static class Device {
        public final BluetoothDevice raw;
        public String name;
        public int rssi;

        Device(BluetoothDevice raw, String name, int rssi) {
            this.raw = raw;
            this.name = name;
            this.rssi = rssi;
        }

        public String address() {
            return raw.getAddress();
        }

        @Override
        public String toString() {
            return (name == null || name.isEmpty() ? "(no name)" : name) + "  " + address() + "  " + rssi + "dBm";
        }
    }

    private final Context context;
    private final Listener listener;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final BluetoothManager manager;
    private final BluetoothAdapter adapter;
    private final Ucd2.Reassembler reassembler = new Ucd2.Reassembler();
    private final Map<String, Device> devices = new LinkedHashMap<>();
    private final Map<Integer, Pending> pending = new LinkedHashMap<>();
    private final ArrayDeque<Task> queue = new ArrayDeque<>();

    private BluetoothLeScanner scanner;
    private boolean scanning;
    private BluetoothGatt gatt;
    private BluetoothGattCharacteristic writeChar;
    private BluetoothGattCharacteristic notifyChar;
    private int mtu = 23;
    private int seq;
    private int mid = 1;
    private boolean discoveryStarted;
    private boolean ready;
    private Task current;
    private boolean writing;
    private String gattDump = "";

    public BleLab(Context context, Listener listener) {
        this.context = context.getApplicationContext();
        this.listener = listener;
        this.manager = (BluetoothManager) this.context.getSystemService(Context.BLUETOOTH_SERVICE);
        this.adapter = manager == null ? null : manager.getAdapter();
    }

    public boolean isReady() {
        return ready && gatt != null && writeChar != null;
    }

    public boolean isScanning() {
        return scanning;
    }

    public boolean bluetoothEnabled() {
        return adapter != null && adapter.isEnabled();
    }

    public int mtu() {
        return mtu;
    }

    public String connectedName() {
        try {
            return gatt == null ? "" : gatt.getDevice().getName();
        } catch (SecurityException e) {
            return "";
        }
    }

    // ------------------------------------------------------------------
    // Scan
    // ------------------------------------------------------------------

    private final ScanCallback scanCallback = new ScanCallback() {
        @Override
        public void onScanResult(int callbackType, ScanResult result) {
            addResult(result);
        }

        @Override
        public void onBatchScanResults(List<ScanResult> results) {
            for (ScanResult r : results) {
                addResult(r);
            }
        }

        @Override
        public void onScanFailed(int errorCode) {
            scanning = false;
            main.post(() -> {
                listener.onLog("SYS", "扫描失败 error=" + errorCode);
                listener.onScan(new ArrayList<>(devices.values()), false);
            });
        }
    };

    private void addResult(ScanResult result) {
        BluetoothDevice device = result.getDevice();
        String name = null;
        try {
            name = device.getName();
        } catch (SecurityException ignored) {
        }
        if (name == null && result.getScanRecord() != null) {
            name = result.getScanRecord().getDeviceName();
        }
        final String finalName = name;
        final int rssi = result.getRssi();
        main.post(() -> {
            Device d = devices.get(device.getAddress());
            if (d == null) {
                devices.put(device.getAddress(), new Device(device, finalName, rssi));
            } else {
                d.rssi = rssi;
                if (finalName != null && !finalName.isEmpty()) {
                    d.name = finalName;
                }
            }
            listener.onScan(new ArrayList<>(devices.values()), true);
        });
    }

    private final Runnable stopScanRunnable = () -> stopScan();

    public void startScan() {
        if (adapter == null) {
            listener.onLog("SYS", "本机没有 BLE 适配器");
            return;
        }
        if (!adapter.isEnabled()) {
            listener.onLog("SYS", "蓝牙未开启");
            return;
        }
        if (scanning) {
            return;
        }
        try {
            scanner = adapter.getBluetoothLeScanner();
            if (scanner == null) {
                listener.onLog("SYS", "BluetoothLeScanner 不可用（权限/定位服务？）");
                return;
            }
            devices.clear();
            ScanSettings settings = new ScanSettings.Builder()
                    .setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY)
                    .build();
            scanner.startScan(null, settings, scanCallback);
            scanning = true;
            listener.onScan(new ArrayList<>(devices.values()), true);
            listener.onLog("SYS", "开始扫描 12s");
            main.postDelayed(stopScanRunnable, 12000);
        } catch (SecurityException e) {
            listener.onLog("SYS", "扫描权限不足: " + e.getMessage());
        } catch (RuntimeException e) {
            listener.onLog("SYS", "扫描异常: " + e);
        }
    }

    public void stopScan() {
        main.removeCallbacks(stopScanRunnable);
        if (!scanning) {
            return;
        }
        scanning = false;
        try {
            if (scanner != null) {
                scanner.stopScan(scanCallback);
            }
        } catch (SecurityException ignored) {
        }
        listener.onScan(new ArrayList<>(devices.values()), false);
        listener.onLog("SYS", "扫描结束");
    }

    // ------------------------------------------------------------------
    // Connect
    // ------------------------------------------------------------------

    private final Runnable discoveryFallback = () -> {
        if (!discoveryStarted) {
            startDiscovery();
        }
    };

    private final BluetoothGattCallback gattCallback = new BluetoothGattCallback() {
        @Override
        public void onConnectionStateChange(BluetoothGatt g, int status, int newState) {
            if (newState == BluetoothProfile.STATE_CONNECTED) {
                main.post(() -> {
                    listener.onState("已连接，协商 MTU…");
                    listener.onLog("SYS", "GATT 已连接 status=" + status);
                });
                if (!g.requestMtu(517)) {
                    startDiscovery();
                } else {
                    main.postDelayed(discoveryFallback, 1500);
                }
            } else if (newState == BluetoothProfile.STATE_DISCONNECTED) {
                main.post(() -> {
                    ready = false;
                    listener.onState("已断开");
                    listener.onLog("SYS", "GATT 断开 status=" + status);
                    closeQuietly();
                });
            }
        }

        @Override
        public void onMtuChanged(BluetoothGatt g, int newMtu, int status) {
            mtu = newMtu;
            main.post(() -> listener.onLog("SYS", "MTU=" + newMtu + " status=" + status));
            startDiscovery();
        }

        @Override
        public void onServicesDiscovered(BluetoothGatt g, int status) {
            main.post(() -> onServices(g, status));
        }

        @Override
        public void onCharacteristicWrite(BluetoothGatt g, BluetoothGattCharacteristic ch, int status) {
            main.post(() -> onWriteResult(status));
        }

        @Override
        public void onDescriptorWrite(BluetoothGatt g, BluetoothGattDescriptor descriptor, int status) {
            main.post(() -> {
                listener.onLog("SYS", "CCCD 订阅完成 status=" + status);
                ready = true;
                announceReady();
            });
        }

        @Override
        public void onCharacteristicChanged(BluetoothGatt g, BluetoothGattCharacteristic ch, byte[] value) {
            handleNotify(value);
        }

        @Override
        @SuppressWarnings("deprecation")
        public void onCharacteristicChanged(BluetoothGatt g, BluetoothGattCharacteristic ch) {
            handleNotify(ch.getValue());
        }

        @Override
        public void onCharacteristicRead(BluetoothGatt g, BluetoothGattCharacteristic ch,
                                         byte[] value, int status) {
            handleRead(ch.getUuid(), value, status);
        }

        @Override
        @SuppressWarnings("deprecation")
        public void onCharacteristicRead(BluetoothGatt g, BluetoothGattCharacteristic ch, int status) {
            handleRead(ch.getUuid(), ch.getValue(), status);
        }
    };

    private void handleNotify(byte[] value) {
        if (value == null || value.length == 0) {
            return;
        }
        final List<Ucd2.Frame> frames = reassembler.feed(value);
        if (!frames.isEmpty()) {
            main.post(() -> {
                for (Ucd2.Frame f : frames) {
                    listener.onFrame(f);
                    Pending p = pending.get(f.messageId);
                    if (p != null && f.isResponse() && !p.done) {
                        p.done = true;
                        main.removeCallbacks(p.timeout);
                        pending.remove(f.messageId);
                        p.cb.onReply(f, false);
                    }
                }
            });
        }
    }

    private void handleRead(UUID uuid, byte[] value, int status) {
        String hex = value == null ? "" : Ucd2.hex(value);
        main.post(() -> listener.onLog("SYS", "读 " + uuid + " status=" + status + " -> " + hex));
    }

    public void readCharacteristic(UUID uuid) {
        if (gatt == null) {
            listener.onLog("SYS", "未连接，无法读取");
            return;
        }
        BluetoothGattCharacteristic target = null;
        for (BluetoothGattService service : gatt.getServices()) {
            target = service.getCharacteristic(uuid);
            if (target != null) {
                break;
            }
        }
        if (target == null) {
            listener.onLog("SYS", "没有特征值 " + uuid);
            return;
        }
        try {
            if (gatt.readCharacteristic(target)) {
                listener.onLog("SYS", "读取 " + uuid + " …");
            } else {
                listener.onLog("SYS", "readCharacteristic 返回 false（GATT 忙？）");
            }
        } catch (SecurityException e) {
            listener.onLog("SYS", "读取权限不足: " + e.getMessage());
        }
    }

    private void onServices(BluetoothGatt g, int status) {
        if (status != BluetoothGatt.GATT_SUCCESS) {
            listener.onLog("SYS", "服务发现失败 status=" + status);
            return;
        }
        BluetoothGattService svc = g.getService(SERVICE);
        if (svc == null) {
            listener.onLog("SYS", "没有 BE80 服务");
            return;
        }
        writeChar = svc.getCharacteristic(WRITE);
        notifyChar = svc.getCharacteristic(NOTIFY);
        if (writeChar == null) {
            listener.onLog("SYS", "没有 BE81 写通道");
            return;
        }
        buildGattDump();
        if (notifyChar != null) {
            boolean ok = g.setCharacteristicNotification(notifyChar, true);
            BluetoothGattDescriptor cccd = notifyChar.getDescriptor(CCCD);
            if (cccd != null) {
                cccd.setValue(BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE);
                g.writeDescriptor(cccd);
                listener.onLog("SYS", "订阅 BE82… setNotification=" + ok);
            } else {
                listener.onLog("SYS", "BE82 没有 CCCD，直接标记就绪");
                ready = true;
                announceReady();
            }
        } else {
            listener.onLog("SYS", "没有 BE82 通知通道");
            ready = true;
            announceReady();
        }
    }

    private void buildGattDump() {
        StringBuilder sb = new StringBuilder();
        for (BluetoothGattService s : gatt.getServices()) {
            sb.append("service ").append(s.getUuid()).append('\n');
            for (BluetoothGattCharacteristic c : s.getCharacteristics()) {
                sb.append("  char ").append(c.getUuid()).append("  [")
                        .append(properties(c.getProperties())).append("]\n");
            }
        }
        gattDump = sb.toString();
        listener.onGattDump(gattDump);
        listener.onLog("SYS", "GATT:\n" + gattDump);
    }

    public String gattDump() {
        return gattDump;
    }

    private static String properties(int p) {
        StringBuilder sb = new StringBuilder();
        if ((p & BluetoothGattCharacteristic.PROPERTY_READ) != 0) sb.append("R");
        if ((p & BluetoothGattCharacteristic.PROPERTY_WRITE) != 0) sb.append("/W");
        if ((p & BluetoothGattCharacteristic.PROPERTY_WRITE_NO_RESPONSE) != 0) sb.append("/WNR");
        if ((p & BluetoothGattCharacteristic.PROPERTY_NOTIFY) != 0) sb.append("/N");
        if ((p & BluetoothGattCharacteristic.PROPERTY_INDICATE) != 0) sb.append("/I");
        return sb.toString();
    }

    private void announceReady() {
        String name = "";
        try {
            name = gatt.getDevice().getName();
        } catch (SecurityException ignored) {
        }
        listener.onState("已连接 " + (name == null ? "" : name) + " | MTU " + mtu + " | BE82 已订阅");
        main.postDelayed(() -> {
            if (isReady()) {
                send(15, new byte[0], 2500, (frame, timeout) -> {
                    if (frame != null) {
                        listener.onLog("SYS", "状态查询成功: " + frame.summary());
                    }
                });
            }
        }, 400);
    }

    public boolean connect(Device device) {
        if (gatt != null) {
            closeQuietly();
        }
        if (adapter == null) {
            return false;
        }
        try {
            listener.onState("连接 " + device.address() + " …");
            listener.onLog("SYS", "connectGatt " + device.address());
            ready = false;
            discoveryStarted = false;
            mtu = 23;
            reassembler.reset();
            gatt = device.raw.connectGatt(context, false, gattCallback, BluetoothDevice.TRANSPORT_LE);
            return gatt != null;
        } catch (SecurityException e) {
            listener.onLog("SYS", "连接权限不足: " + e.getMessage());
            return false;
        }
    }

    public void disconnect() {
        ready = false;
        try {
            if (gatt != null) {
                gatt.disconnect();
            }
        } catch (Exception ignored) {
        }
        main.postDelayed(this::closeQuietly, 300);
        listener.onState("已断开");
    }

    private void closeQuietly() {
        ready = false;
        failPending();
        current = null;
        writing = false;
        queue.clear();
        if (gatt != null) {
            try {
                gatt.close();
            } catch (Exception ignored) {
            }
            gatt = null;
        }
        writeChar = null;
        notifyChar = null;
        reassembler.reset();
    }

    private void failPending() {
        for (Pending p : new ArrayList<>(pending.values())) {
            if (!p.done) {
                p.done = true;
                main.removeCallbacks(p.timeout);
                p.cb.onReply(null, true);
            }
        }
        pending.clear();
    }

    private void failCurrent() {
        if (current != null && current.pending != null && !current.pending.done) {
            Pending p = current.pending;
            p.done = true;
            main.removeCallbacks(p.timeout);
            pending.remove(p.mid);
            p.cb.onReply(null, true);
        }
    }

    private void startDiscovery() {
        if (discoveryStarted || gatt == null) {
            return;
        }
        discoveryStarted = true;
        main.removeCallbacks(discoveryFallback);
        try {
            if (!gatt.discoverServices()) {
                listener.onLog("SYS", "discoverServices() 返回 false");
            }
        } catch (SecurityException e) {
            listener.onLog("SYS", "服务发现权限不足: " + e.getMessage());
        }
    }

    // ------------------------------------------------------------------
    // Write queue
    // ------------------------------------------------------------------

    private static class Task {
        final byte[] frame;
        int offset;
        int chunk;
        final Pending pending;

        Task(byte[] frame, Pending pending) {
            this.frame = frame;
            this.pending = pending;
        }
    }

    private class Pending {
        final int mid;
        final int timeoutMs;
        final Reply cb;
        boolean done;
        Runnable timeout;

        Pending(int mid, int timeoutMs, Reply cb) {
            this.mid = mid;
            this.timeoutMs = timeoutMs;
            this.cb = cb;
        }

        void arm() {
            if (done) {
                return;
            }
            timeout = () -> {
                if (!done) {
                    done = true;
                    pending.remove(mid);
                    cb.onReply(null, true);
                }
            };
            main.postDelayed(timeout, timeoutMs);
        }
    }

    public int send(int code, byte[] body, int timeoutMs, Reply reply) {
        if (!isReady()) {
            listener.onLog("SYS", "未就绪，无法发送 code=" + code);
            if (reply != null) {
                main.post(() -> reply.onReply(null, true));
            }
            return -1;
        }
        int useMid = mid;
        mid = mid >= 0x3FFFFFFE ? 1 : mid + 1;
        int useSeq = seq & 0xFF;
        seq = (seq + 1) & 0xFF;
        byte[] frame = Ucd2.buildFrame(useSeq, code, useMid, body);
        Pending p = reply == null ? null : new Pending(useMid, timeoutMs, reply);
        if (p != null) {
            pending.put(useMid, p);
        }
        listener.onLog("TX", "code=" + code + name(code) + " mid=" + useMid + " seq=" + useSeq
                + " body=" + Ucd2.hex(body) + " | " + Ucd2.hex(frame));
        enqueue(new Task(frame, p));
        return useMid;
    }

    public void sendRaw(byte[] frame) {
        if (!isReady()) {
            listener.onLog("SYS", "未就绪，无法发送原始帧");
            return;
        }
        listener.onLog("TX", "RAW | " + Ucd2.hex(frame));
        enqueue(new Task(frame, null));
    }

    private static String name(int code) {
        String n = Ucd2.codeName(code);
        return n.isEmpty() ? "" : "(" + n + ")";
    }

    private void enqueue(Task task) {
        queue.add(task);
        pump();
    }

    private void pump() {
        if (writing || current != null || queue.isEmpty() || gatt == null || writeChar == null) {
            return;
        }
        current = queue.poll();
        writing = true;
        writeChunk();
    }

    @SuppressWarnings("deprecation")
    private void writeChunk() {
        if (current == null || gatt == null || writeChar == null) {
            writing = false;
            return;
        }
        int max = Math.max(20, Math.min(200, mtu - 3));
        int remaining = current.frame.length - current.offset;
        int n = Math.min(max, remaining);
        byte[] chunk = Arrays.copyOfRange(current.frame, current.offset, current.offset + n);
        current.chunk = n;
        writeChar.setWriteType(BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT);
        writeChar.setValue(chunk);
        boolean ok;
        try {
            ok = gatt.writeCharacteristic(writeChar);
        } catch (SecurityException e) {
            listener.onLog("SYS", "写权限不足: " + e.getMessage());
            ok = false;
        }
        if (!ok) {
            listener.onLog("SYS", "writeCharacteristic 返回 false（第 " + current.offset + " 字节）");
            failCurrent();
            current = null;
            writing = false;
            main.postDelayed(this::pump, 60);
            return;
        }
        final Task task = current;
        main.postDelayed(() -> {
            if (current == task && writing) {
                listener.onLog("SYS", "写超时，丢弃当前帧并继续队列");
                failCurrent();
                current = null;
                writing = false;
                pump();
            }
        }, 2500);
    }

    private void onWriteResult(int status) {
        if (!writing || current == null) {
            return;
        }
        if (status != BluetoothGatt.GATT_SUCCESS) {
            listener.onLog("SYS", "写入失败 status=" + status);
            failCurrent();
            current = null;
            writing = false;
            main.postDelayed(this::pump, 40);
            return;
        }
        current.offset += current.chunk;
        if (current.offset < current.frame.length) {
            writeChunk();
            return;
        }
        Task done = current;
        current = null;
        writing = false;
        if (done.pending != null) {
            done.pending.arm();
        }
        main.postDelayed(this::pump, 15);
    }

    public void close() {
        stopScan();
        disconnect();
    }

    public static String fmtMtu(int mtu) {
        return String.format(Locale.US, "%d", mtu);
    }

    public boolean isConnected() {
        return gatt != null;
    }

    public BluetoothAdapter adapter() {
        return adapter;
    }

    public int pendingCount() {
        return pending.size();
    }

    public boolean isWriting() {
        return writing;
    }

    @SuppressWarnings("unused")
    public int queued() {
        return queue.size();
    }

    public static boolean isInsta(String name, String address) {
        String n = name == null ? "" : name.toLowerCase(Locale.US);
        return n.contains("insta") || n.contains("ace") || n.contains("gk") || n.contains("orbit");
    }

    public static String sdkTag() {
        return "Android " + Build.VERSION.RELEASE + " (SDK " + Build.VERSION.SDK_INT + ")";
    }
}
