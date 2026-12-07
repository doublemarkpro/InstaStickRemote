package com.insta.ucd2lab;

import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Date;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.TreeMap;

/** In-memory session record that can be exported as one plain-text file. */
public class LogBook {
    private final List<String> lines = new ArrayList<>();
    private final SimpleDateFormat clock = new SimpleDateFormat("HH:mm:ss.SSS", Locale.US);
    private final SimpleDateFormat full = new SimpleDateFormat("yyyy-MM-dd HH:mm:ss", Locale.US);
    private final Map<Integer, Integer> codeCounts = new TreeMap<>();
    private final Map<Integer, Integer> eventCounts = new TreeMap<>();
    private final long startedAt = System.currentTimeMillis();

    private int tx;
    private int rx;
    private int heartbeats;
    private int events;
    private int checksumErrors;
    private String device = "(未连接)";
    private String mtu = "-";
    private String gatt = "(尚未发现 GATT)";
    private String phone = "";

    public synchronized void setDevice(String device, int mtu) {
        this.device = device;
        this.mtu = String.valueOf(mtu);
    }

    public synchronized void setMtu(int mtu) {
        this.mtu = String.valueOf(mtu);
    }

    public synchronized void setGatt(String gatt) {
        if (gatt != null && !gatt.isEmpty()) {
            this.gatt = gatt;
        }
    }

    public synchronized void setPhone(String phone) {
        this.phone = phone;
    }

    public synchronized String add(String dir, String message) {
        String line = "[" + clock.format(new Date()) + "] [" + dir + "] " + message;
        lines.add(line);
        if (lines.size() > 40000) {
            lines.subList(0, 10000).clear();
        }
        if ("TX".equals(dir)) {
            tx++;
        } else if ("RX".equals(dir)) {
            rx++;
        }
        return line;
    }

    public synchronized void addHeartbeat() {
        heartbeats++;
    }

    public synchronized void countCode(int code) {
        Integer c = codeCounts.get(code);
        codeCounts.put(code, c == null ? 1 : c + 1);
        if (code >= 8192) {
            events++;
            Integer e = eventCounts.get(code);
            eventCounts.put(code, e == null ? 1 : e + 1);
        }
    }

    public synchronized void checksumError() {
        checksumErrors++;
    }

    public synchronized void clear() {
        lines.clear();
        codeCounts.clear();
        eventCounts.clear();
        tx = 0;
        rx = 0;
        heartbeats = 0;
        events = 0;
        checksumErrors = 0;
    }

    public synchronized List<String> linesSnapshot() {
        return new ArrayList<>(lines);
    }

    public synchronized int lineCount() {
        return lines.size();
    }

    public synchronized int heartbeats() {
        return heartbeats;
    }

    public synchronized int txCount() {
        return tx;
    }

    public synchronized int rxCount() {
        return rx;
    }

    public synchronized int eventCount() {
        return events;
    }

    public synchronized String counters() {
        return "TX " + tx + "  RX " + rx + "  HB " + heartbeats + "  EVT " + events
                + "  lines " + lines.size();
    }

    public synchronized String exportText(String appVersion) {
        StringBuilder sb = new StringBuilder();
        sb.append("=== Insta360 UCD2 Lab log ===\n");
        sb.append("generated : ").append(full.format(new Date())).append('\n');
        sb.append("app       : ").append(appVersion).append('\n');
        sb.append("phone     : ").append(phone).append('\n');
        sb.append("camera    : ").append(device).append('\n');
        sb.append("mtu       : ").append(mtu).append('\n');
        sb.append("duration  : ").append((System.currentTimeMillis() - startedAt) / 1000).append(" s\n");
        sb.append('\n').append("--- GATT ---\n").append(gatt).append('\n');
        sb.append("--- frames ---\n");
        for (String line : lines) {
            sb.append(line).append('\n');
        }
        sb.append("--- summary ---\n");
        sb.append("tx=").append(tx).append(" rx=").append(rx)
                .append(" heartbeats=").append(heartbeats)
                .append(" events=").append(events)
                .append(" checksumErrors=").append(checksumErrors).append('\n');
        sb.append("codes:");
        for (Map.Entry<Integer, Integer> e : codeCounts.entrySet()) {
            sb.append(' ').append(e.getKey()).append('x').append(e.getValue());
        }
        sb.append('\n');
        if (!eventCounts.isEmpty()) {
            sb.append("events seen:\n");
            for (Map.Entry<Integer, Integer> e : eventCounts.entrySet()) {
                sb.append("  ").append(e.getKey()).append(" x").append(e.getValue())
                        .append(' ').append(Ucd2.eventName(e.getKey())).append('\n');
            }
        }
        return sb.toString();
    }

    public synchronized Map<Integer, Integer> eventCounts() {
        return new LinkedHashMap<>(eventCounts);
    }
}
