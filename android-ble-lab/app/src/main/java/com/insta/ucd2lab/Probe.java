package com.insta.ucd2lab;

import android.os.Handler;
import android.os.Looper;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Set;
import java.util.TreeSet;

/** Automated read-only reconnaissance: option maps, photography maps, code sweep. */
public class Probe {
    public interface Host {
        void log(String message);

        void done(String summary);
    }

    /** Codes that change camera state when fired with an empty body. */
    private static final Set<Integer> DANGEROUS = new HashSet<>(Arrays.asList(
            1, 2, 3, 4, 5, 6, 12, 22, 23, 24, 32, 33, 34, 41, 48, 51, 52, 56, 57,
            61, 62, 69, 70, 74, 86, 89, 90, 122, 123, 134, 164, 168, 170, 176,
            193, 219, 232, 240, 241));

    private static final String[] PHOTO_NAMES = {
            "", "CHANNEL", "BRIGHTNESS", "CONTRAST", "SATURATION", "HUE", "SHARPNESS",
            "EXPOSURE_BIAS", "EXPOSURE_MODE", "EXPOSURE_PROG", "EXPOSURE_MANUAL",
            "AE_METER_MODE", "AE_WEIGHT", "WHITE_BALANCE", "FLICKER", "EV_INDEX",
            "AUTO_VIDEO", "AUTO_STILL", "GAMMA_MODE", "LONG_EXPOSURE", "STILL_EXPOSURE",
            "VIDEO_EXPOSURE", "PREVIEW_MCTF", "PREVIEW_SPORT", "ISO_TOP", "RAW_TYPE",
            "SELF_TIMER", "AEB_NUM", "PREVIEW_SPORT_LEVEL", "RECORD_DURATION", "PHOTO_SIZE_ID",
            "RECORD_RESOLUTION", "PHOTO_BITRATE", "FOV_TYPE", "FLOWSTATE_BASE", "COLOR_MODE",
            "RES_LIMIT", "ACCEL_FREQ", "FOCAL_LENGTH", "WB_VALUE", "PHOTO_RESOLUTION",
            "REMAINING_TIME", "DARK_EIS", "FLOWSTATE_LEVEL", "BURST_NUM", "CACHE_NUM",
            "METERING_ENABLE", "TIME_INFO", "PRESET_MODE", "PRESET_SUB", "PRESET_NAME",
            "BURST_TIME", "CACHE_ENABLE", "ZOOM_SCALE", "MAX_REC_TIME", "FLOWSTATE_CV5",
            "STARLAPSE_EXPORT", "TIMESHIFT_SPEED", "VIDEO_FLOWSTATE", "DOUBLE_ZOOM",
            "STROBE_FPS", "PANO_EXPOSURE", "VIDEO_SELFIE", "HDR_SWITCH", "RTMP_BITRATE",
            "RTMP_VIDEO_BITRATE", "RTMP_AUDIO_BITRATE", "RTMP_VIDEO_ENCODER",
            "RTMP_AUDIO_ENCODER", "RTMP_PLATFORM", "FLOWSTATE_HORIZON", "PURE_ENHANC",
            "I_LOG_SWITCH", "COLOR_RECOVERY", "VLP_EULER", "VLP_RES", "VLP_FOV",
            "PHOTO_HDR_TYPE", "DISTORTION", "VIRTUAL_PTZ", "CENTER_POINT", "PTZ_FOV",
            "TRACKING_RESET", "FACE_OPTIMIZE", "VLP_QUAT", "LIVEPHOTO", "P3_SWITCH",
            "P3_PARAM", "MACROLENS", "BEAUTY_SWITCH", "BEAUTY_PARAM", "GIMBAL_OPTIONS",
            "GIMBAL_STATUS", "AF_MODE", "AF_TRIGGER", "AF_DISTANCE", "SELFIE_MIRROR",
            "AUTO_TRACKING", "GIMBAL_PANO", "REMAINING_LIST", "IQ_3A", "FOVC",
            "BLUE_LEVEL", "NOISE_LEVEL", "GAMMA_LEVEL", "AF_SCENE", "INITIAL_PERSPECTIVE",
            "TOUCH_AF", "REBUILD_PRE", "ACTIONVIEW", "VERSION", "BORDER_STYLE"};

    private final BleLab ble;
    private final Host host;
    private final Handler h = new Handler(Looper.getMainLooper());
    private final Set<Integer> options = new TreeSet<>();
    private final List<String> candidates = new ArrayList<>();
    private boolean running;
    private int token = 1;
    private int photoMode = 7;

    public Probe(BleLab ble, Host host) {
        this.ble = ble;
        this.host = host;
    }

    public boolean isRunning() {
        return running;
    }

    private boolean alive(int t) {
        return running && t == token;
    }

    private boolean stopIfDisconnected() {
        if (!ble.isReady()) {
            finish("连接已断开，探测停止");
            return true;
        }
        return false;
    }

    private boolean begin(String title) {
        if (!ble.isReady()) {
            host.log("未连接相机，无法探测");
            return false;
        }
        running = true;
        token++;
        options.clear();
        candidates.clear();
        host.log("=== " + title + " ===");
        return true;
    }

    private void finish(String summary) {
        running = false;
        host.done(summary);
    }

    public void stop() {
        if (running) {
            running = false;
            token++;
            host.done("已停止");
        }
    }

    private void next(int t, Runnable runnable) {
        if (!alive(t)) {
            return;
        }
        h.postDelayed(() -> {
            if (alive(t)) {
                runnable.run();
            }
        }, 40);
    }

    // ------------------------------------------------------------------
    // Recon
    // ------------------------------------------------------------------

    public void recon(int photoMode) {
        this.photoMode = photoMode;
        if (!begin("一键侦察")) {
            return;
        }
        int t = token;
        identity(t, () -> sweepOptions(t, () -> sweepPhoto(t, photoMode,
                () -> finish("侦察完成：设备选项 " + options.size() + " 个，摄影选项见上方"))));
    }

    private void identity(int t, Runnable done) {
        host.log("-- 身份/固件/状态 --");
        ble.send(8, Ucd2.pbIntsUnpacked(1, Arrays.asList(48, 30, 15, 11, 20, 176, 97, 128)), 2500,
                (frame, timeout) -> {
                    if (!alive(t)) {
                        return;
                    }
                    if (frame == null) {
                        host.log("GET_OPTIONS 身份: 超时");
                    } else {
                        host.log("GET_OPTIONS 身份: " + frame.summary());
                        for (int id : Ucd2.optionReplyIds(frame.body)) {
                            options.add(id);
                        }
                    }
                    ble.send(242, new byte[0], 2000, (fw, toFw) -> {
                        if (!alive(t)) {
                            return;
                        }
                        host.log("固件: " + (fw == null ? "超时" : fw.summary()));
                        ble.send(15, new byte[0], 2000, (st, toSt) -> {
                            if (!alive(t)) {
                                return;
                            }
                            host.log("拍摄状态: " + (st == null ? "超时" : st.summary()));
                            next(t, done);
                        });
                    });
                });
    }

    // ------------------------------------------------------------------
    // Options 0..195
    // ------------------------------------------------------------------

    public void sweepOptions() {
        if (!begin("设备选项扫描 0..195")) {
            return;
        }
        int t = token;
        sweepOptions(t, () -> finish("设备选项扫描完成，支持 " + options.size() + " 个"));
    }

    private void sweepOptions(int t, Runnable done) {
        if (options.isEmpty()) {
            host.log("-- 设备选项（code 8）--");
        }
        stepOptions(t, 0, done);
    }

    private void stepOptions(int t, int start, Runnable done) {
        if (!alive(t) || stopIfDisconnected()) {
            return;
        }
        if (start > 195) {
            host.log("支持的设备选项 (" + options.size() + "): " + optionSummary());
            host.log("option ids: " + options);
            next(t, done);
            return;
        }
        List<Integer> batch = new ArrayList<>();
        for (int i = start; i <= Math.min(start + 11, 195); i++) {
            batch.add(i);
        }
        ble.send(8, Ucd2.pbIntsUnpacked(1, batch), 1600, (frame, timeout) -> {
            if (!alive(t)) {
                return;
            }
            if (frame == null) {
                host.log(String.format(Locale.US, "opts %3d..%-3d -> timeout", start, start + 11));
            } else {
                List<Integer> got = Ucd2.optionReplyIds(frame.body);
                options.addAll(got);
                host.log(String.format(Locale.US, "opts %3d..%-3d -> %s", start, start + 11, got));
            }
            next(t, () -> stepOptions(t, start + 12, done));
        });
    }

    private String optionSummary() {
        StringBuilder sb = new StringBuilder();
        for (int id : options) {
            if (sb.length() > 0) {
                sb.append(", ");
            }
            sb.append(id).append('(').append(Ucd2.optionName(id)).append(')');
        }
        return sb.toString();
    }

    // ------------------------------------------------------------------
    // Photography options 0..112 for one FunctionMode
    // ------------------------------------------------------------------

    public void sweepPhoto(int mode) {
        this.photoMode = mode;
        if (!begin("摄影选项扫描 mode=" + mode)) {
            return;
        }
        int t = token;
        sweepPhoto(t, mode, () -> finish("摄影选项扫描完成 mode=" + mode));
    }

    private void sweepPhoto(int t, int mode, Runnable done) {
        host.log("-- 摄影选项（code 10, function_mode=" + mode + "）--");
        stepPhoto(t, mode, 0, new TreeSet<>(), done);
    }

    private void stepPhoto(int t, int mode, int start, Set<Integer> found, Runnable done) {
        if (!alive(t) || stopIfDisconnected()) {
            return;
        }
        if (start > 112) {
            StringBuilder sb = new StringBuilder();
            for (int id : found) {
                if (sb.length() > 0) {
                    sb.append(", ");
                }
                String n = id < PHOTO_NAMES.length ? PHOTO_NAMES[id] : "?";
                sb.append(id).append('(').append(n).append(')');
            }
            host.log("mode=" + mode + " 支持的摄影选项 (" + found.size() + "): " + sb);
            next(t, done);
            return;
        }
        List<Integer> batch = new ArrayList<>();
        for (int i = start; i <= Math.min(start + 23, 112); i++) {
            batch.add(i);
        }
        byte[] body = Ucd2.concat(Ucd2.pbIntsUnpacked(1, batch), Ucd2.pbInt(2, mode));
        ble.send(10, body, 2000, (frame, timeout) -> {
            if (!alive(t)) {
                return;
            }
            if (frame == null) {
                host.log(String.format(Locale.US, "photo m%d %3d..%-3d -> timeout", mode, start, start + 23));
            } else {
                List<Integer> got = Ucd2.photoReplyTypes(frame.body);
                found.addAll(got);
                host.log(String.format(Locale.US, "photo m%d %3d..%-3d -> %s", mode, start, start + 23, got));
                if (got.isEmpty() && frame.body.length > 0) {
                    host.log("   raw: " + Ucd2.hex(frame.body));
                }
            }
            next(t, () -> stepPhoto(t, mode, start + 24, found, done));
        });
    }

    // ------------------------------------------------------------------
    // Command-code sweep (empty bodies, dangerous codes skipped)
    // ------------------------------------------------------------------

    public void sweepCodes() {
        if (!begin("命令码扫描 0..260（跳过危险码）")) {
            return;
        }
        int t = token;
        host.log("跳过 " + DANGEROUS.size() + " 个状态改变码: " + DANGEROUS);
        stepCode(t, 0);
    }

    private void stepCode(int t, int code) {
        if (!alive(t) || stopIfDisconnected()) {
            return;
        }
        if (code > 260) {
            host.log("=== 候选（200 + 非空 body）===");
            if (candidates.isEmpty()) {
                host.log("(无)");
            }
            for (String c : candidates) {
                host.log(c);
            }
            finish("命令码扫描完成，候选 " + candidates.size() + " 条");
            return;
        }
        if (DANGEROUS.contains(code)) {
            next(t, () -> stepCode(t, code + 1));
            return;
        }
        String name = Ucd2.codeName(code);
        ble.send(code, new byte[0], 900, (frame, timeout) -> {
            if (!alive(t)) {
                return;
            }
            if (frame == null) {
                host.log(String.format(Locale.US, "%3d %-30s -> timeout", code, name));
            } else if (frame.code == 200 && frame.body.length > 0) {
                String text = Ucd2.dump(frame.body).replace("\n", " ").trim();
                candidates.add(code + " " + name + " body=" + Ucd2.hex(frame.body) + " proto=" + text);
                host.log(String.format(Locale.US, "%3d %-30s -> 200 %s  <== KEEP", code, name, text));
            } else {
                host.log(String.format(Locale.US, "%3d %-30s -> %d %s", code, name, frame.code,
                        frame.body.length == 0 ? "(empty)" : Ucd2.hex(frame.body)));
            }
            next(t, () -> stepCode(t, code + 1));
        });
    }
}


