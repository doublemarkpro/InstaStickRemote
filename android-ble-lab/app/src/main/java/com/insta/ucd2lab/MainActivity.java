package com.insta.ucd2lab;

import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.bluetooth.BluetoothAdapter;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.ContentValues;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.provider.MediaStore;
import android.provider.Settings;
import android.text.Editable;
import android.text.InputType;
import android.text.TextWatcher;
import android.view.View;
import android.view.ViewGroup;
import android.widget.AdapterView;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ListView;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;
import android.widget.ViewFlipper;

import java.io.File;
import java.io.FileOutputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Date;
import java.util.List;
import java.util.Locale;
import java.util.UUID;

public class MainActivity extends Activity implements BleLab.Listener, Probe.Host {
    private static final String APP_VERSION = "1.0";
    private static final int REQ_PERMS = 10;
    private static final int REQ_ENABLE_BT = 20;
    private static final int REQ_WRITE = 30;

    private static final int BG = 0xFF121214;
    private static final int PANEL = 0xFF1D1D21;
    private static final int TEXT = 0xFFEDEDED;
    private static final int MUTED = 0xFF9E9E9E;
    private static final int ACCENT = 0xFF4FC3F7;
    private static final int OK = 0xFF81C784;

    private final Handler ui = new Handler(Looper.getMainLooper());
    private final List<BleLab.Device> devices = new ArrayList<>();
    private final LogBook logBook = new LogBook();

    private BleLab ble;
    private Probe probe;
    private ArrayAdapter<BleLab.Device> deviceAdapter;

    private TextView tvStatus;
    private TextView tvLog;
    private TextView tvProbe;
    private TextView tvCounters;
    private TextView tvPreview;
    private TextView tvProbeStatus;
    private ScrollView logScroll;
    private ViewFlipper flipper;
    private Button[] tabs;
    private Button scanButton;
    private Button stopScanButton;
    private Button disconnectButton;
    private CheckBox cbHeartbeat;
    private CheckBox cbAutoScroll;
    private EditText etCode;
    private EditText etBody;
    private EditText etRaw;
    private EditText etProbeMode;

    private boolean showHeartbeat;
    private boolean autoScroll = true;
    private long lastScrollAt;
    private String lastExportPath = "";

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        logBook.setPhone(Build.MANUFACTURER + " " + Build.MODEL + " / " + BleLab.sdkTag());
        buildUi();
        ble = new BleLab(this, this);
        probe = new Probe(ble, this);
        if (!hasPermissions()) {
            requestPermissions(neededPermissions(), REQ_PERMS);
        }
        logLine("SYS", "UCD2 Lab " + APP_VERSION + " / " + BleLab.sdkTag());
        logLine("SYS", "用法：扫描 → 点击相机连接 → 订阅 BE82 后到「指令」或「探测」页");
    }

    // ------------------------------------------------------------------
    // UI construction
    // ------------------------------------------------------------------

    private int dp(float value) {
        return Math.round(value * getResources().getDisplayMetrics().density);
    }

    private TextView text(String value, float sp, int color) {
        TextView tv = new TextView(this);
        tv.setText(value);
        tv.setTextSize(sp);
        tv.setTextColor(color);
        return tv;
    }

    private Button button(String value, View.OnClickListener listener) {
        Button b = new Button(this);
        b.setText(value);
        b.setAllCaps(false);
        b.setTextSize(12.5f);
        b.setMinWidth(0);
        b.setMinimumWidth(0);
        b.setPadding(dp(4), dp(2), dp(4), dp(2));
        b.setOnClickListener(listener);
        return b;
    }

    private LinearLayout row(View... views) {
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        for (View v : views) {
            LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(0,
                    ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
            p.setMargins(dp(3), dp(3), dp(3), dp(3));
            row.addView(v, p);
        }
        return row;
    }

    private LinearLayout section(String title, View... views) {
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setBackgroundColor(PANEL);
        box.setPadding(dp(6), dp(6), dp(6), dp(8));
        TextView heading = text(title, 14, ACCENT);
        heading.setTypeface(Typeface.DEFAULT_BOLD);
        heading.setPadding(dp(4), dp(4), dp(4), dp(2));
        box.addView(heading);
        for (View v : views) {
            box.addView(v, new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        }
        return box;
    }

    private EditText field(String hint, String value) {
        EditText e = new EditText(this);
        e.setHint(hint);
        e.setText(value);
        e.setTextSize(13);
        e.setTextColor(TEXT);
        e.setHintTextColor(MUTED);
        e.setBackgroundColor(0xFF26262B);
        e.setPadding(dp(8), dp(6), dp(8), dp(6));
        e.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        return e;
    }

    private void buildUi() {
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(BG);
        root.setPadding(dp(8), dp(8), dp(8), dp(4));
        setContentView(root);

        TextView title = text("UCD2 Lab · Insta360", 19, TEXT);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        root.addView(title);

        tvStatus = text("未连接", 12, MUTED);
        tvStatus.setPadding(0, dp(2), 0, dp(6));
        root.addView(tvStatus);

        tabs = new Button[4];
        LinearLayout tabRow = new LinearLayout(this);
        tabRow.setOrientation(LinearLayout.HORIZONTAL);
        String[] names = {"设备", "指令", "探测", "日志"};
        for (int i = 0; i < names.length; i++) {
            final int index = i;
            Button b = button(names[i], v -> setTab(index));
            tabs[i] = b;
            LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(0,
                    ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
            p.setMargins(dp(2), 0, dp(2), dp(4));
            tabRow.addView(b, p);
        }
        root.addView(tabRow);

        flipper = new ViewFlipper(this);
        root.addView(flipper, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        flipper.addView(buildDevicesPage());
        flipper.addView(buildCommandsPage());
        flipper.addView(buildProbePage());
        flipper.addView(buildLogPage());
        setTab(0);
    }

    private View buildDevicesPage() {
        LinearLayout page = new LinearLayout(this);
        page.setOrientation(LinearLayout.VERTICAL);
        scanButton = button("扫描 12s", v -> startScanChecked());
        stopScanButton = button("停止扫描", v -> ble.stopScan());
        stopScanButton.setEnabled(false);
        disconnectButton = button("断开", v -> {
            if (ble.isConnected()) {
                ble.disconnect();
            }
        });
        disconnectButton.setEnabled(false);
        page.addView(row(scanButton, stopScanButton, disconnectButton));
        TextView hint = text("点击设备连接；名字通常等于序列号后 6 位，如 ABC123。", 11.5f, MUTED);
        hint.setPadding(dp(4), dp(2), dp(4), dp(6));
        page.addView(hint);

        ListView list = new ListView(this);
        list.setBackgroundColor(PANEL);
        list.setDividerHeight(dp(1));
        deviceAdapter = new ArrayAdapter<BleLab.Device>(this, android.R.layout.simple_list_item_1, devices) {
            @Override
            public View getView(int position, View convertView, ViewGroup parent) {
                TextView tv = convertView instanceof TextView
                        ? (TextView) convertView : text("", 13, TEXT);
                BleLab.Device d = getItem(position);
                String name = d == null || d.name == null || d.name.isEmpty() ? "(no name)" : d.name;
                tv.setText(name + "\n" + (d == null ? "" : d.address() + "   " + d.rssi + " dBm"));
                tv.setTextColor(TEXT);
                tv.setTextSize(13);
                tv.setPadding(dp(10), dp(7), dp(10), dp(7));
                return tv;
            }
        };
        list.setAdapter(deviceAdapter);
        list.setOnItemClickListener((AdapterView<?> parent, View view, int position, long id) -> {
            if (position < 0 || position >= devices.size()) {
                return;
            }
            BleLab.Device d = devices.get(position);
            ble.stopScan();
            if (!ble.bluetoothEnabled()) {
                requestBluetooth(true);
                return;
            }
            if (!hasConnectPermission()) {
                requestPermissions(neededPermissions(), REQ_PERMS);
                return;
            }
            ble.connect(d);
        });
        page.addView(list, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
        return page;
    }

    private View buildCommandsPage() {
        ScrollView scroll = new ScrollView(this);
        LinearLayout content = new LinearLayout(this);
        content.setOrientation(LinearLayout.VERTICAL);
        scroll.addView(content);

        content.addView(section("快速指令",
                row(button("拍照", v -> sendCode(3, new byte[0], "拍照")),
                        button("录像开始", v -> sendCode(4, new byte[0], "录像开始")),
                        button("录像停止", v -> sendCode(5, new byte[0], "录像停止"))),
                row(button("拍摄状态", v -> sendCode(15, new byte[0], "查询状态")),
                        button("固件版本", v -> sendCode(242, new byte[0], "查询固件")),
                        button("参数 JSON", v -> sendCode(216, new byte[0], "相机参数 JSON"))),
                row(button("读模式 40/41", v -> sendCode(8,
                                Ucd2.pbIntsUnpacked(1, java.util.Arrays.asList(40, 41)), "读取模式")),
                        button("蓝牙唤醒开", v -> sendCode(7,
                                Ucd2.concat(Ucd2.pbInt(1, 97), Ucd2.pbBytes(2, Ucd2.pbInt(97, 1))),
                                "打开蓝牙唤醒")),
                        button("关机 219", v -> confirmShutdown()))));

        content.addView(section("模式切换（SET_OPTIONS 7）",
                row(button("拍照", v -> sendMode(40, 0)),
                        button("录像", v -> sendMode(41, 0)),
                        button("延时", v -> sendMode(41, 2))),
                row(button("移动延时", v -> sendMode(41, 4)),
                        button("循环录制", v -> sendMode(41, 6)),
                        button("慢动作", v -> sendMode(41, 9))),
                row(button("夜景 Pure", v -> sendMode(41, 11)),
                        button("星空延时", v -> sendMode(40, 7)),
                        button("间隔拍照", v -> sendMode(40, 2)))));

        content.addView(section("摄影参数（SET_PHOTO_OPTIONS 9, fm=7）",
                row(button("HDR 开", v -> sendHdr(true)),
                        button("HDR 关", v -> sendHdr(false)),
                        button("读参数", v -> readPhotoOptions())),
                row(button("变焦 1x", v -> sendZoom(1.0)),
                        button("变焦 2x", v -> sendZoom(2.0)),
                        button("变焦 3x", v -> sendZoom(3.0)))));

        etCode = field("code（十进制或 0x）", "8");
        etBody = field("body HEX（可空格）", "08 28 08 29");
        tvPreview = text("", 10.5f, MUTED);
        tvPreview.setTypeface(Typeface.MONOSPACE);
        tvPreview.setPadding(dp(4), dp(2), dp(4), dp(2));
        TextWatcher watcher = new TextWatcher() {
            @Override
            public void beforeTextChanged(CharSequence s, int start, int count, int after) {
            }

            @Override
            public void onTextChanged(CharSequence s, int start, int before, int count) {
                updatePreview();
            }

            @Override
            public void afterTextChanged(Editable s) {
            }
        };
        etCode.addTextChangedListener(watcher);
        etBody.addTextChangedListener(watcher);
        updatePreview();
        etRaw = field("完整 UCD2 帧 HEX（原样发送）", "");
        content.addView(section("自定义帧",
                row(button("发送 UCD2（自动 mid）", v -> sendCustom()),
                        button("发送原始帧", v -> sendRawFrame())),
                etCode, etBody, tvPreview, etRaw));

        content.addView(section("诊断",
                row(button("协议自检", v -> logLine("SYS", "协议自检:\n" + Ucd2.selfTest())),
                        button("读 BE83", v -> readChar("0000be83-0000-1000-8000-00805f9b34fb")),
                        button("清空日志", v -> clearLog())),
                row(button("导出 GATT 到日志", v -> logLine("SYS", "GATT:\n" + ble.gattDump())))));
        return scroll;
    }

    private View buildProbePage() {
        LinearLayout page = new LinearLayout(this);
        page.setOrientation(LinearLayout.VERTICAL);

        page.addView(row(button("一键侦察", v -> probe.recon(probeMode())),
                button("停止", v -> probe.stop())));
        page.addView(row(button("扫描设备选项 0-195", v -> probe.sweepOptions()),
                button("扫描命令码 0-260", v -> probe.sweepCodes())));

        etProbeMode = field("摄影 mode（默认 7）", "7");
        etProbeMode.setInputType(InputType.TYPE_CLASS_NUMBER);
        LinearLayout photoRow = new LinearLayout(this);
        photoRow.setOrientation(LinearLayout.HORIZONTAL);
        photoRow.addView(etProbeMode, new LinearLayout.LayoutParams(0,
                ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        photoRow.addView(button("扫描摄影选项", v -> probe.sweepPhoto(probeMode())),
                new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 2f));
        page.addView(photoRow);

        tvProbeStatus = text("就绪", 12, MUTED);
        tvProbeStatus.setPadding(dp(4), dp(4), dp(4), dp(4));
        page.addView(tvProbeStatus);

        ScrollView probeScroll = new ScrollView(this);
        tvProbe = text("", 10.5f, TEXT);
        tvProbe.setTypeface(Typeface.MONOSPACE);
        tvProbe.setTextIsSelectable(true);
        probeScroll.addView(tvProbe);
        page.addView(probeScroll, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
        return page;
    }

    private View buildLogPage() {
        LinearLayout page = new LinearLayout(this);
        page.setOrientation(LinearLayout.VERTICAL);

        LinearLayout top = new LinearLayout(this);
        top.setOrientation(LinearLayout.VERTICAL);
        LinearLayout boxes = new LinearLayout(this);
        boxes.setOrientation(LinearLayout.HORIZONTAL);
        cbHeartbeat = new CheckBox(this);
        cbHeartbeat.setText("显示心跳");
        cbHeartbeat.setTextColor(MUTED);
        cbHeartbeat.setTextSize(12);
        cbHeartbeat.setPadding(0, 0, dp(14), 0);
        cbHeartbeat.setOnCheckedChangeListener((b, checked) -> showHeartbeat = checked);
        cbAutoScroll = new CheckBox(this);
        cbAutoScroll.setText("自动滚动");
        cbAutoScroll.setTextColor(MUTED);
        cbAutoScroll.setTextSize(12);
        cbAutoScroll.setChecked(true);
        cbAutoScroll.setOnCheckedChangeListener((b, checked) -> autoScroll = checked);
        boxes.addView(cbHeartbeat);
        boxes.addView(cbAutoScroll);
        top.addView(boxes);
        tvCounters = text("", 11, MUTED);
        tvCounters.setPadding(dp(4), 0, dp(4), dp(2));
        top.addView(tvCounters);
        page.addView(top);

        logScroll = new ScrollView(this);
        logScroll.setBackgroundColor(PANEL);
        tvLog = text("", 10.5f, TEXT);
        tvLog.setTypeface(Typeface.MONOSPACE);
        tvLog.setTextIsSelectable(true);
        tvLog.setPadding(dp(6), dp(6), dp(6), dp(6));
        logScroll.addView(tvLog);
        page.addView(logScroll, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        page.addView(row(button("导出并分享", v -> exportLog()),
                button("复制", v -> copyLog()),
                button("清空", v -> clearLog())));
        TextView hint = text("导出到 Downloads/UCD2Lab/，同时打开分享面板；也可直接复制粘贴。", 10.5f, MUTED);
        hint.setPadding(dp(5), 0, dp(5), dp(4));
        page.addView(hint);
        return page;
    }

    private void setTab(int index) {
        flipper.setDisplayedChild(index);
        for (int i = 0; i < tabs.length; i++) {
            tabs[i].setTextColor(i == index ? Color.BLACK : TEXT);
            tabs[i].setBackgroundColor(i == index ? ACCENT : 0xFF2A2A2F);
        }
    }

    // ------------------------------------------------------------------
    // Logging
    // ------------------------------------------------------------------

    private void logLine(String dir, String message) {
        String line = logBook.add(dir, message);
        appendUi(line);
    }

    private void appendUi(String line) {
        if (tvLog == null) {
            return;
        }
        String shortLine = line.length() > 1200 ? line.substring(0, 1200) + " …" : line;
        tvLog.append(shortLine);
        tvLog.append("\n");
        if (tvLog.length() > 220000) {
            CharSequence all = tvLog.getText();
            int cut = all.toString().indexOf('\n', 60000);
            if (cut > 0) {
                tvLog.setText(all.subSequence(cut + 1, all.length()));
            }
        }
        updateCounters();
        if (autoScroll && System.currentTimeMillis() - lastScrollAt > 120) {
            lastScrollAt = System.currentTimeMillis();
            logScroll.post(() -> logScroll.fullScroll(View.FOCUS_DOWN));
        }
    }

    private void updateCounters() {
        if (tvCounters != null) {
            tvCounters.setText(logBook.counters());
        }
    }

    private void clearLog() {
        logBook.clear();
        if (tvLog != null) {
            tvLog.setText("");
        }
        lastExportPath = "";
        logLine("SYS", "日志已清空");
        updateCounters();
    }

    // ------------------------------------------------------------------
    // BLE listener
    // ------------------------------------------------------------------

    @Override
    public void onState(String state) {
        runOnUiThread(() -> {
            tvStatus.setText(state);
            if (disconnectButton != null) {
                disconnectButton.setEnabled(state.startsWith("已连接") && state.contains("BE82"));
            }
            if (state.startsWith("已连接") && state.contains("MTU")) {
                setTab(1);
                String name = state;
                int bar = name.indexOf('|');
                if (bar > 0) {
                    name = name.substring(0, bar).trim();
                }
                logBook.setDevice(name, ble.mtu());
            }
        });
    }

    @Override
    public void onLog(String dir, String message) {
        runOnUiThread(() -> logLine(dir, message));
    }

    @Override
    public void onFrame(Ucd2.Frame frame) {
        runOnUiThread(() -> {
            if (frame.isHeartbeat()) {
                logBook.addHeartbeat();
                updateCounters();
                if (showHeartbeat) {
                    logLine("HB", frame.summary());
                }
                return;
            }
            logBook.countCode(frame.code);
            if (frame.isEvent()) {
                logLine("EVT", frame.summary());
            } else {
                logLine("RX", frame.summary());
            }
        });
    }

    @Override
    public void onGattDump(String dump) {
        logBook.setGatt(dump);
    }

    @Override
    public void onScan(List<BleLab.Device> list, boolean scanning) {
        runOnUiThread(() -> {
            devices.clear();
            devices.addAll(list);
            if (deviceAdapter != null) {
                deviceAdapter.notifyDataSetChanged();
            }
            scanButton.setEnabled(!scanning);
            stopScanButton.setEnabled(scanning);
            if (!ble.isReady()) {
                tvStatus.setText(scanning ? "扫描中…" : "未连接");
            }
        });
    }

    // ------------------------------------------------------------------
    // Probe host
    // ------------------------------------------------------------------

    @Override
    public void log(String message) {
        runOnUiThread(() -> {
            logLine("PROBE", message);
            if (tvProbe != null) {
                tvProbe.append(message);
                tvProbe.append("\n");
                if (tvProbe.length() > 60000) {
                    tvProbe.setText(tvProbe.getText().subSequence(tvProbe.length() - 40000,
                            tvProbe.length()));
                }
            }
            if (tvProbeStatus != null) {
                tvProbeStatus.setText(probe != null && probe.isRunning() ? "运行中…" : "就绪");
            }
        });
    }

    @Override
    public void done(String summary) {
        runOnUiThread(() -> {
            logLine("PROBE", "DONE: " + summary);
            if (tvProbeStatus != null) {
                tvProbeStatus.setText(summary);
            }
            Toast.makeText(this, summary, Toast.LENGTH_SHORT).show();
        });
    }

    private int probeMode() {
        try {
            return Integer.parseInt(etProbeMode.getText().toString().trim());
        } catch (Exception e) {
            return 7;
        }
    }

    // ------------------------------------------------------------------
    // Commands
    // ------------------------------------------------------------------

    private void sendCode(int code, byte[] body, String label) {
        if (!ble.isReady()) {
            toast("未连接相机");
            return;
        }
        logLine("SYS", "→ " + label + " (code " + code + ")");
        ble.send(code, body, 6000, (frame, timeout) -> runOnUiThread(() -> {
            if (timeout) {
                logLine("SYS", label + " 无回复（超时）");
            } else {
                logLine("SYS", label + " 完成 code=" + frame.code);
            }
        }));
    }

    private void sendMode(int option, int value) {
        byte[] body = Ucd2.concat(Ucd2.pbInt(1, option), Ucd2.pbBytes(2, Ucd2.pbInt(option, value)));
        sendCode(7, body, "切模式 option=" + option + " value=" + value);
    }

    private void sendHdr(boolean on) {
        byte[] body = Ucd2.concat(
                Ucd2.concat(Ucd2.pbBytes(1, Ucd2.varint(63)), Ucd2.pbBytes(2, Ucd2.pbInt(63, on ? 1 : 0))),
                Ucd2.pbInt(3, 7));
        sendCode(9, body, "HDR " + (on ? "开" : "关"));
    }

    private void sendZoom(double scale) {
        byte[] body = Ucd2.concat(
                Ucd2.concat(Ucd2.pbBytes(1, Ucd2.varint(53)), Ucd2.pbBytes(2, Ucd2.pbDouble(53, scale))),
                Ucd2.pbInt(3, 7));
        sendCode(9, body, "变焦 " + scale + "x");
    }

    private void readPhotoOptions() {
        byte[] body = Ucd2.concat(
                Ucd2.pbIntsUnpacked(1, java.util.Arrays.asList(7, 21, 31, 33, 35, 39, 53, 59, 63)),
                Ucd2.pbInt(2, 7));
        sendCode(10, body, "读取摄影参数 fm=7");
    }

    private void confirmShutdown() {
        new AlertDialog.Builder(this)
                .setTitle("远程关机")
                .setMessage("发送 code 219 后相机会立即断电并断开 BLE。继续？")
                .setPositiveButton("发送", (d, w) -> sendCode(219, new byte[0], "关机"))
                .setNegativeButton("取消", null)
                .show();
    }

    private int parseCode(String text) {
        String s = text.trim();
        if (s.startsWith("0x") || s.startsWith("0X")) {
            return Integer.parseInt(s.substring(2), 16);
        }
        return Integer.parseInt(s);
    }

    private void updatePreview() {
        try {
            int code = parseCode(etCode.getText().toString());
            byte[] body = Ucd2.parseHex(etBody.getText().toString());
            byte[] frame = Ucd2.buildFrame(1, code, 1, body);
            tvPreview.setText("自动帧: " + Ucd2.hex(frame));
        } catch (Exception e) {
            tvPreview.setText("自动帧: " + e.getMessage());
        }
    }

    private void sendCustom() {
        try {
            int code = parseCode(etCode.getText().toString());
            byte[] body = Ucd2.parseHex(etBody.getText().toString());
            sendCode(code, body, "自定义 code=" + code);
        } catch (Exception e) {
            toast("参数错误: " + e.getMessage());
        }
    }

    private void sendRawFrame() {
        try {
            byte[] frame = Ucd2.parseHex(etRaw.getText().toString());
            if (frame.length < 16) {
                toast("帧太短");
                return;
            }
            ble.sendRaw(frame);
        } catch (Exception e) {
            toast("HEX 错误: " + e.getMessage());
        }
    }

    private void readChar(String uuid) {
        if (!ble.isReady()) {
            toast("未连接相机");
            return;
        }
        ble.readCharacteristic(UUID.fromString(uuid));
    }

    // ------------------------------------------------------------------
    // Permissions / scan
    // ------------------------------------------------------------------

    private String[] neededPermissions() {
        if (Build.VERSION.SDK_INT >= 31) {
            return new String[]{Manifest.permission.BLUETOOTH_SCAN,
                    Manifest.permission.BLUETOOTH_CONNECT};
        }
        return new String[]{Manifest.permission.ACCESS_FINE_LOCATION};
    }

    private boolean hasPermissions() {
        for (String p : neededPermissions()) {
            if (checkSelfPermission(p) != PackageManager.PERMISSION_GRANTED) {
                return false;
            }
        }
        return true;
    }

    private boolean hasConnectPermission() {
        if (Build.VERSION.SDK_INT >= 31) {
            return checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT)
                    == PackageManager.PERMISSION_GRANTED;
        }
        return true;
    }

    private void startScanChecked() {
        if (!hasPermissions()) {
            requestPermissions(neededPermissions(), REQ_PERMS);
            return;
        }
        if (ble.adapter() == null) {
            toast("本机不支持 BLE");
            return;
        }
        if (!ble.bluetoothEnabled()) {
            requestBluetooth(false);
            return;
        }
        if (Build.VERSION.SDK_INT <= 30) {
            try {
                int mode = Settings.Secure.getInt(getContentResolver(), Settings.Secure.LOCATION_MODE);
                if (mode == 0) {
                    toast("Android 11 及以下扫描 BLE 需要打开定位服务");
                }
            } catch (Exception ignored) {
            }
        }
        ble.startScan();
    }

    private void requestBluetooth(boolean connect) {
        Intent intent = new Intent(BluetoothAdapter.ACTION_REQUEST_ENABLE);
        try {
            startActivityForResult(intent, REQ_ENABLE_BT);
        } catch (Exception e) {
            toast("无法打开蓝牙: " + e.getMessage());
        }
    }

    @Override
    public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] grantResults) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults);
        if (requestCode == REQ_PERMS) {
            boolean ok = grantResults.length > 0;
            for (int r : grantResults) {
                ok &= r == PackageManager.PERMISSION_GRANTED;
            }
            if (ok) {
                toast("权限已授予，可以扫描");
            } else {
                logLine("SYS", "权限被拒绝，无法扫描/连接");
                toast("缺少蓝牙权限");
            }
        } else if (requestCode == REQ_WRITE) {
            if (grantResults.length > 0 && grantResults[0] == PackageManager.PERMISSION_GRANTED) {
                exportLog();
            }
        }
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode == REQ_ENABLE_BT) {
            logLine("SYS", resultCode == RESULT_OK ? "蓝牙已开启" : "蓝牙未开启");
        }
    }

    // ------------------------------------------------------------------
    // Export
    // ------------------------------------------------------------------

    private void exportLog() {
        String text = logBook.exportText(APP_VERSION);
        try {
            Uri uri = saveExport(text);
            if (uri == null) {
                return;
            }
            lastExportPath = uri.toString();
            logLine("SYS", "日志已导出: " + lastExportPath);
            share(uri);
        } catch (Exception e) {
            logLine("SYS", "导出失败: " + e);
            toast("导出失败: " + e.getMessage());
        }
    }

    private Uri saveExport(String text) throws Exception {
        String name = "ucd2-log-"
                + new SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(new Date()) + ".txt";
        byte[] bytes = text.getBytes(StandardCharsets.UTF_8);
        if (Build.VERSION.SDK_INT >= 29) {
            Uri uri = Api29.save(this, name, bytes);
            lastExportPath = "Downloads/UCD2Lab/" + name;
            Toast.makeText(this, "已保存 " + lastExportPath, Toast.LENGTH_SHORT).show();
            return uri;
        }
        if (checkSelfPermission(Manifest.permission.WRITE_EXTERNAL_STORAGE)
                != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(new String[]{Manifest.permission.WRITE_EXTERNAL_STORAGE}, REQ_WRITE);
            return null;
        }
        File dir = new File(Environment.getExternalStoragePublicDirectory(
                Environment.DIRECTORY_DOWNLOADS), "UCD2Lab");
        if (!dir.exists() && !dir.mkdirs()) {
            throw new IllegalStateException("无法创建目录 " + dir);
        }
        File file = new File(dir, name);
        try (FileOutputStream out = new FileOutputStream(file)) {
            out.write(bytes);
        }
        lastExportPath = file.getAbsolutePath();
        Toast.makeText(this, "已保存 " + lastExportPath, Toast.LENGTH_SHORT).show();
        return Uri.fromFile(file);
    }

    /** Kept in a separate class so API 26-28 never load MediaStore.Downloads. */
    @android.annotation.TargetApi(29)
    private static final class Api29 {
        static Uri save(Context context, String name, byte[] bytes) throws Exception {
            ContentValues values = new ContentValues();
            values.put(MediaStore.MediaColumns.DISPLAY_NAME, name);
            values.put(MediaStore.MediaColumns.MIME_TYPE, "text/plain");
            values.put(MediaStore.MediaColumns.RELATIVE_PATH,
                    Environment.DIRECTORY_DOWNLOADS + "/UCD2Lab");
            Uri uri = context.getContentResolver()
                    .insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, values);
            if (uri == null) {
                throw new IllegalStateException("MediaStore insert 返回 null");
            }
            try (OutputStream out = context.getContentResolver().openOutputStream(uri)) {
                if (out == null) {
                    throw new IllegalStateException("无法打开输出流");
                }
                out.write(bytes);
            }
            return uri;
        }
    }

    private void share(Uri uri) {
        Intent send = new Intent(Intent.ACTION_SEND);
        send.setType("text/plain");
        send.putExtra(Intent.EXTRA_STREAM, uri);
        send.putExtra(Intent.EXTRA_SUBJECT, "UCD2 Lab log");
        send.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        try {
            startActivity(Intent.createChooser(send, "分享 UCD2 日志"));
        } catch (Exception e) {
            logLine("SYS", "分享失败（文件已保存）: " + e);
        }
    }

    private void copyLog() {
        ClipboardManager cm = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
        ClipData data = ClipData.newPlainText("UCD2 Lab log", logBook.exportText(APP_VERSION));
        cm.setPrimaryClip(data);
        toast("日志已复制到剪贴板");
    }

    private void toast(String text) {
        Toast.makeText(this, text, Toast.LENGTH_SHORT).show();
    }

    @Override
    protected void onDestroy() {
        if (ble != null) {
            ble.close();
        }
        super.onDestroy();
    }
}




