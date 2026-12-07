package com.insta.ucd2lab;

import java.io.ByteArrayOutputStream;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/**
 * UCD2 wire format used by Insta360 Ace Pro 3 (and the wider Insta360 family).
 *
 * Frame: "UCD2" | ver | headerLen | type | seq | payloadLen(u32le) | payload | checksum(u32le)
 * Message payload: code(u16le) | contentType(u8) | messageId(u32le) | reserved(u16) | protobuf
 *
 * The checksum is NOT zlib/Ethernet CRC-32. It is an MSB-first 0x04C11DB7
 * word-fed variant: init 0xFFFFFFFF, XOR each byte into the low byte, then four
 * table rounds per byte, no final XOR, stored little-endian.
 */
public final class Ucd2 {
    public static final int PLAIN_HEADER = 12;
    public static final int ENCRYPTED_HEADER = 43;
    public static final int TYPE_MEDIA = 1;
    public static final int TYPE_MESSAGE = 4;
    public static final int TYPE_HEARTBEAT = 5;

    private static final byte[] MAGIC = {'U', 'C', 'D', '2'};
    private static final int[] TABLE = new int[256];

    static {
        for (int i = 0; i < 256; i++) {
            int v = i << 24;
            for (int b = 0; b < 8; b++) {
                v = (v & 0x80000000) != 0 ? (v << 1) ^ 0x04C11DB7 : v << 1;
            }
            TABLE[i] = v;
        }
    }

    private Ucd2() {
    }

    public static int checksum(byte[] data, int off, int len) {
        int v = 0xFFFFFFFF;
        for (int i = 0; i < len; i++) {
            v ^= data[off + i] & 0xFF;
            for (int r = 0; r < 4; r++) {
                int idx = (v >>> 24) & 0xFF;
                v = (v << 8) ^ TABLE[idx];
            }
        }
        return v;
    }

    public static int checksum(byte[] data) {
        return checksum(data, 0, data.length);
    }

    public static byte[] buildFrame(int seq, int code, int mid, byte[] body) {
        int bodyLen = body == null ? 0 : body.length;
        int payloadLen = 9 + bodyLen;
        byte[] out = new byte[PLAIN_HEADER + payloadLen + 4];
        out[0] = 'U';
        out[1] = 'C';
        out[2] = 'D';
        out[3] = '2';
        out[4] = 1;
        out[5] = PLAIN_HEADER;
        out[6] = TYPE_MESSAGE;
        out[7] = (byte) (seq & 0xFF);
        putLe32(out, 8, payloadLen);
        putLe16(out, 12, code);
        out[14] = 2;
        putLe32(out, 15, (mid & 0x3FFFFFFF) | 0x80000000);
        putLe16(out, 19, 0);
        if (bodyLen > 0) {
            System.arraycopy(body, 0, out, 21, bodyLen);
        }
        int cs = checksum(out, 0, out.length - 4);
        putLe32(out, out.length - 4, cs);
        return out;
    }

    private static void putLe16(byte[] out, int off, int v) {
        out[off] = (byte) v;
        out[off + 1] = (byte) (v >>> 8);
    }

    private static void putLe32(byte[] out, int off, int v) {
        out[off] = (byte) v;
        out[off + 1] = (byte) (v >>> 8);
        out[off + 2] = (byte) (v >>> 16);
        out[off + 3] = (byte) (v >>> 24);
    }

    public static int le16(byte[] b, int off) {
        return (b[off] & 0xFF) | ((b[off + 1] & 0xFF) << 8);
    }

    public static int le32(byte[] b, int off) {
        return (b[off] & 0xFF) | ((b[off + 1] & 0xFF) << 8)
                | ((b[off + 2] & 0xFF) << 16) | ((b[off + 3] & 0xFF) << 24);
    }

    public static String hex(byte[] b) {
        if (b == null) {
            return "";
        }
        StringBuilder sb = new StringBuilder(b.length * 3);
        for (byte x : b) {
            sb.append(String.format(Locale.US, "%02X ", x & 0xFF));
        }
        return sb.toString().trim();
    }

    public static byte[] parseHex(String text) {
        String s = text == null ? "" : text.replaceAll("[^0-9A-Fa-f]", "");
        if ((s.length() & 1) != 0) {
            throw new IllegalArgumentException("HEX 长度必须是偶数");
        }
        byte[] out = new byte[s.length() / 2];
        for (int i = 0; i < out.length; i++) {
            out[i] = (byte) Integer.parseInt(s.substring(i * 2, i * 2 + 2), 16);
        }
        return out;
    }

    public static final class Frame {
        public int type;
        public int seq;
        public int headerLength;
        public int code;
        public int contentType;
        public int messageId;
        public byte[] body = new byte[0];
        public byte[] raw = new byte[0];
        public boolean encrypted;
        public long receivedAt;

        public boolean isHeartbeat() {
            return type == TYPE_HEARTBEAT || (type == TYPE_MESSAGE && code == 20601);
        }

        public boolean isResponse() {
            return type == TYPE_MESSAGE && (code == 200 || code == 500);
        }

        public boolean isEvent() {
            return type == TYPE_MESSAGE && code >= 8192;
        }

        public String summary() {
            if (isHeartbeat()) {
                return "HEARTBEAT seq=" + seq;
            }
            if (encrypted) {
                return "ENCRYPTED headerLen=" + headerLength + " raw=" + hex(raw);
            }
            String name = isEvent() ? eventName(code) : codeName(code);
            String bodyText = body.length == 0 ? "" : " body=" + proto().replace("\n", " ");
            return "type=" + type + " seq=" + seq + " code=" + code
                    + (name.isEmpty() ? "" : "(" + name + ")")
                    + " mid=" + messageId + bodyText + " | raw=" + hex(raw);
        }

        public String proto() {
            return Ucd2.dump(body);
        }
    }

    /** Streaming reassembler: notification boundaries are not frame boundaries. */
    public static final class Reassembler {
        private final ByteArrayOutputStream buffer = new ByteArrayOutputStream();

        public List<Frame> feed(byte[] chunk) {
            buffer.write(chunk, 0, chunk.length);
            byte[] data = buffer.toByteArray();
            List<Frame> out = new ArrayList<>();
            int off = 0;
            while (off + PLAIN_HEADER <= data.length) {
                int start = findMagic(data, off);
                if (start < 0) {
                    // Keep a possible split magic prefix.
                    off = Math.max(off, data.length - 3);
                    break;
                }
                if (start + PLAIN_HEADER > data.length) {
                    off = start;
                    break;
                }
                int hdrLen = data[start + 5] & 0xFF;
                int type = data[start + 6] & 0xFF;
                if (data[start + 4] != 1
                        || (hdrLen != PLAIN_HEADER && hdrLen != ENCRYPTED_HEADER)) {
                    off = start + 1;
                    continue;
                }
                int payloadLen = le32(data, start + 8);
                int total = hdrLen + payloadLen + 4;
                if (payloadLen < 0 || total < hdrLen + 4 || start + total > data.length) {
                    off = start;
                    break;
                }
                int stored = le32(data, start + total - 4);
                if (checksum(data, start, total - 4) != stored) {
                    off = start + 1;
                    continue;
                }
                Frame f = new Frame();
                f.type = type;
                f.seq = data[start + 7] & 0xFF;
                f.headerLength = hdrLen;
                f.encrypted = hdrLen == ENCRYPTED_HEADER;
                f.raw = slice(data, start, total);
                f.receivedAt = System.currentTimeMillis();
                if (!f.encrypted && type == TYPE_MESSAGE && payloadLen >= 9) {
                    int p = start + hdrLen;
                    f.code = le16(data, p);
                    f.contentType = data[p + 2] & 0xFF;
                    f.messageId = le32(data, p + 3) & 0x3FFFFFFF;
                    f.body = slice(data, p + 9, payloadLen - 9);
                }
                out.add(f);
                off = start + total;
            }
            // Rebuild the buffer with the unconsumed tail.
            byte[] rest = new byte[data.length - off];
            System.arraycopy(data, off, rest, 0, rest.length);
            buffer.reset();
            buffer.write(rest, 0, rest.length);
            if (buffer.size() > 65536) {
                buffer.reset();
            }
            return out;
        }

        public void reset() {
            buffer.reset();
        }
    }

    private static int findMagic(byte[] data, int off) {
        for (int i = off; i + 4 <= data.length; i++) {
            if (data[i] == 'U' && data[i + 1] == 'C' && data[i + 2] == 'D' && data[i + 3] == '2') {
                return i;
            }
        }
        return -1;
    }

    private static byte[] slice(byte[] data, int off, int len) {
        if (len <= 0) {
            return new byte[0];
        }
        byte[] out = new byte[len];
        System.arraycopy(data, off, out, 0, len);
        return out;
    }

    // ------------------------------------------------------------------
    // Minimal protobuf
    // ------------------------------------------------------------------

    public static final class Field {
        public int number;
        public int wire;
        public long value;
        public byte[] bytes;
    }

    public static List<Field> parseFields(byte[] data) {
        List<Field> out = new ArrayList<>();
        int[] pos = {0};
        while (pos[0] < data.length) {
            long tag = readVarint(data, pos);
            int number = (int) (tag >>> 3);
            int wire = (int) (tag & 7);
            if (number <= 0) {
                throw new IllegalArgumentException("field number 0");
            }
            Field f = new Field();
            f.number = number;
            f.wire = wire;
            if (wire == 0) {
                f.value = readVarint(data, pos);
            } else if (wire == 1) {
                if (pos[0] + 8 > data.length) {
                    throw new IllegalArgumentException("truncated fixed64");
                }
                f.bytes = slice(data, pos[0], 8);
                pos[0] += 8;
            } else if (wire == 2) {
                long size = readVarint(data, pos);
                if (size < 0 || pos[0] + size > data.length) {
                    throw new IllegalArgumentException("truncated bytes");
                }
                f.bytes = slice(data, pos[0], (int) size);
                pos[0] += (int) size;
            } else if (wire == 5) {
                if (pos[0] + 4 > data.length) {
                    throw new IllegalArgumentException("truncated fixed32");
                }
                f.bytes = slice(data, pos[0], 4);
                pos[0] += 4;
            } else {
                throw new IllegalArgumentException("wire " + wire);
            }
            out.add(f);
        }
        return out;
    }

    private static long readVarint(byte[] data, int[] pos) {
        long value = 0;
        for (int shift = 0; shift < 64; shift += 7) {
            if (pos[0] >= data.length) {
                throw new IllegalArgumentException("truncated varint");
            }
            int b = data[pos[0]++] & 0xFF;
            value |= (long) (b & 0x7F) << shift;
            if ((b & 0x80) == 0) {
                return value;
            }
        }
        throw new IllegalArgumentException("varint overflow");
    }

    public static byte[] varint(long value) {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        while ((value & ~0x7FL) != 0) {
            out.write((int) ((value & 0x7F) | 0x80));
            value >>>= 7;
        }
        out.write((int) (value & 0x7F));
        return out.toByteArray();
    }

    private static byte[] tag(int number, int wire) {
        return varint(((long) number << 3) | wire);
    }

    public static byte[] pbInt(int number, long value) {
        return concat(tag(number, 0), varint(value));
    }

    public static byte[] pbSint(int number, int value) {
        return pbInt(number, ((value << 1) ^ (value >> 31)) & 0xFFFFFFFFL);
    }

    public static byte[] pbBytes(int number, byte[] value) {
        return concat(concat(tag(number, 2), varint(value.length)), value);
    }

    public static byte[] pbDouble(int number, double value) {
        byte[] d = new byte[8];
        long bits = Double.doubleToLongBits(value);
        for (int i = 0; i < 8; i++) {
            d[i] = (byte) (bits >>> (8 * i));
        }
        return concat(tag(number, 1), d);
    }

    public static byte[] concat(byte[] a, byte[] b) {
        byte[] out = new byte[a.length + b.length];
        System.arraycopy(a, 0, out, 0, a.length);
        System.arraycopy(b, 0, out, a.length, b.length);
        return out;
    }

    public static byte[] concat(List<byte[]> parts) {
        int len = 0;
        for (byte[] p : parts) {
            len += p.length;
        }
        byte[] out = new byte[len];
        int off = 0;
        for (byte[] p : parts) {
            System.arraycopy(p, 0, out, off, p.length);
            off += p.length;
        }
        return out;
    }

    public static byte[] pbInts(int number, List<Integer> values) {
        List<byte[]> parts = new ArrayList<>();
        for (int v : values) {
            parts.add(varint(v));
        }
        return pbBytes(number, concat(parts));
    }

    /** Repeated scalar (unpacked), matching the verified GET_OPTIONS request shape. */
    public static byte[] pbIntsUnpacked(int number, List<Integer> values) {
        List<byte[]> parts = new ArrayList<>();
        for (int v : values) {
            parts.add(pbInt(number, v));
        }
        return concat(parts);
    }

    public static String dump(byte[] body) {
        if (body == null || body.length == 0) {
            return "";
        }
        try {
            return dumpFields(body, 0);
        } catch (RuntimeException e) {
            return body.length <= 64 ? hex(body) : "<" + body.length + "B> " + hex(slice(body, 0, 32)) + "…";
        }
    }

    private static String dumpFields(byte[] data, int depth) {
        String indent = repeat("  ", depth);
        List<Field> fields = parseFields(data);
        if (fields.isEmpty()) {
            return "";
        }
        StringBuilder sb = new StringBuilder();
        for (Field f : fields) {
            sb.append(indent).append(f.number).append(": ");
            if (f.wire == 0) {
                sb.append(f.value).append('\n');
            } else if (f.wire == 1) {
                long bits = 0;
                for (int i = 7; i >= 0; i--) {
                    bits = (bits << 8) | (f.bytes[i] & 0xFF);
                }
                sb.append(String.format(Locale.US, "double(%s)", Double.longBitsToDouble(bits)))
                        .append('\n');
            } else if (f.wire == 5) {
                sb.append("fixed32(").append(hex(f.bytes)).append(")\n");
            } else {
                if (isPrintable(f.bytes) && f.bytes.length >= 4) {
                    sb.append('"').append(new String(f.bytes)).append("\"\n");
                } else {
                    boolean nested = false;
                    if (depth < 4) {
                        try {
                            List<Field> sub = parseFields(f.bytes);
                            if (!sub.isEmpty()) {
                                sb.append("{\n").append(dumpFields(f.bytes, depth + 1))
                                        .append(indent).append("}\n");
                                nested = true;
                            }
                        } catch (RuntimeException ignored) {
                        }
                    }
                    if (!nested) {
                        sb.append(hex(f.bytes)).append('\n');
                    }
                }
            }
        }
        return sb.toString();
    }

    private static boolean isPrintable(byte[] b) {
        if (b == null || b.length < 4) {
            return false;
        }
        for (byte x : b) {
            if (x < 32 || x >= 127) {
                return false;
            }
        }
        return true;
    }

    private static String repeat(String s, int n) {
        StringBuilder sb = new StringBuilder();
        for (int i = 0; i < n; i++) {
            sb.append(s);
        }
        return sb.toString();
    }

    /** GetOptions reply: field 1 carries the option ids the camera answered. */
    public static List<Integer> optionReplyIds(byte[] body) {
        List<Integer> ids = new ArrayList<>();
        if (body == null) {
            return ids;
        }
        try {
            for (Field f : parseFields(body)) {
                if (f.number != 1) {
                    continue;
                }
                if (f.wire == 0) {
                    ids.add((int) f.value);
                } else if (f.wire == 2) {
                    int[] pos = {0};
                    while (pos[0] < f.bytes.length) {
                        try {
                            ids.add((int) readVarint(f.bytes, pos));
                        } catch (RuntimeException e) {
                            break;
                        }
                    }
                }
            }
        } catch (RuntimeException ignored) {
        }
        return ids;
    }

    /** Photography reply: field 1 ids or the keys of the field-2 options message. */
    public static List<Integer> photoReplyTypes(byte[] body) {
        List<Integer> ids = optionReplyIds(body);
        if (!ids.isEmpty()) {
            return ids;
        }
        try {
            List<Field> fields = parseFields(body);
            for (Field f : fields) {
                if (f.number == 2 && f.wire == 2) {
                    try {
                        for (Field v : parseFields(f.bytes)) {
                            ids.add(v.number);
                        }
                        return ids;
                    } catch (RuntimeException ignored) {
                    }
                }
            }
            if (fields.size() > 0) {
                for (Field f : fields) {
                    ids.add(f.number);
                }
            }
        } catch (RuntimeException ignored) {
        }
        return ids;
    }

    // ------------------------------------------------------------------
    // Names (verified where marked "observed")
    // ------------------------------------------------------------------

    private static final Map<Integer, String> CODE_NAMES = new LinkedHashMap<>();
    private static final Map<Integer, String> EVENT_NAMES = new LinkedHashMap<>();
    private static final Map<Integer, String> OPTION_NAMES = new LinkedHashMap<>();

    static {
        CODE_NAMES.put(1, "START_LIVE");
        CODE_NAMES.put(2, "STOP_LIVE");
        CODE_NAMES.put(3, "TAKE_PICTURE");
        CODE_NAMES.put(4, "START_CAPTURE");
        CODE_NAMES.put(5, "STOP_CAPTURE");
        CODE_NAMES.put(6, "CANCEL_CAPTURE");
        CODE_NAMES.put(7, "SET_OPTIONS");
        CODE_NAMES.put(8, "GET_OPTIONS");
        CODE_NAMES.put(9, "SET_PHOTO_OPTIONS");
        CODE_NAMES.put(10, "GET_PHOTO_OPTIONS");
        CODE_NAMES.put(11, "GET_FILE_EXTRA");
        CODE_NAMES.put(12, "DELETE_FILES");
        CODE_NAMES.put(13, "GET_FILE_LIST");
        CODE_NAMES.put(14, "TAKE_PICTURE_NO_STORE");
        CODE_NAMES.put(15, "GET_CAPTURE_STATUS");
        CODE_NAMES.put(17, "GET_TIMELAPSE_OPTIONS");
        CODE_NAMES.put(18, "SET_TIMELAPSE_OPTIONS");
        CODE_NAMES.put(22, "START_TIMELAPSE");
        CODE_NAMES.put(23, "STOP_TIMELAPSE");
        CODE_NAMES.put(39, "CHECK_AUTH");
        CODE_NAMES.put(42, "SET_SUBMODE_OPTIONS");
        CODE_NAMES.put(43, "GET_SUBMODE_OPTIONS");
        CODE_NAMES.put(51, "START_HDR_CAPTURE");
        CODE_NAMES.put(52, "STOP_HDR_CAPTURE");
        CODE_NAMES.put(53, "UPLOAD_GPS");
        CODE_NAMES.put(61, "START_TIMESHIFT");
        CODE_NAMES.put(62, "STOP_TIMESHIFT");
        CODE_NAMES.put(63, "SET_FLOWSTATE_ENABLE");
        CODE_NAMES.put(64, "GET_FLOWSTATE_ENABLE");
        CODE_NAMES.put(69, "START_LOOPRECORDING");
        CODE_NAMES.put(70, "STOP_LOOPRECORDING");
        CODE_NAMES.put(71, "GET_RECORDING_FILE");
        CODE_NAMES.put(89, "ENTER_PLAYBACK");
        CODE_NAMES.put(90, "EXIT_PLAYBACK");
        CODE_NAMES.put(122, "START_PRE_REC");
        CODE_NAMES.put(123, "STOP_PRE_REC");
        CODE_NAMES.put(131, "GET_ABNORMAL_CAPTURE");
        CODE_NAMES.put(165, "SET_MAIN_STORAGE");
        CODE_NAMES.put(166, "GET_STORAGE");
        CODE_NAMES.put(170, "SET_ZOOM");
        CODE_NAMES.put(171, "GET_ZOOM");
        CODE_NAMES.put(176, "SET_FAVORITE");
        CODE_NAMES.put(191, "GET_INTERVALREC_CFG");
        CODE_NAMES.put(192, "SET_INTERVALREC_CFG");
        CODE_NAMES.put(193, "INTERVALREC_START_STOP");
        CODE_NAMES.put(216, "GET_CAMERA_PARAMS_JSON");
        CODE_NAMES.put(219, "SET_SHUTDOWN");
        CODE_NAMES.put(226, "GIMBAL_CONTROL");
        CODE_NAMES.put(230, "OPEN_TRACKING");
        CODE_NAMES.put(231, "CLOSE_TRACKING");
        CODE_NAMES.put(237, "OPEN_TRACKING_RECT");
        CODE_NAMES.put(238, "CANCEL_TRACKING");
        CODE_NAMES.put(240, "ENCRYPT_CAPABILITY");
        CODE_NAMES.put(241, "ENCRYPT_KEY_EXCHANGE");
        CODE_NAMES.put(242, "GET_FIRMWARE_VERSIONS");
        CODE_NAMES.put(246, "TRACK_AUTO_DETECT");

        EVENT_NAMES.put(8195, "BATTERY_UPDATE");
        EVENT_NAMES.put(8196, "BATTERY_LOW");
        EVENT_NAMES.put(8197, "SHUTDOWN");
        EVENT_NAMES.put(8198, "STORAGE_UPDATE");
        EVENT_NAMES.put(8199, "STORAGE_FULL");
        EVENT_NAMES.put(8201, "CAPTURE_STOPPED");
        EVENT_NAMES.put(8202, "TAKE_PICTURE_STATE");
        EVENT_NAMES.put(8208, "CURRENT_CAPTURE_STATUS");
        EVENT_NAMES.put(8209, "AUTHORIZATION_RESULT");
        EVENT_NAMES.put(8210, "TIMELAPSE_STATUS");
        EVENT_NAMES.put(8214, "TEMPERATURE");
        EVENT_NAMES.put(8215, "CAM_WIFI_START");
        EVENT_NAMES.put(8220, "EXPOSURE_UPDATE");
        EVENT_NAMES.put(8230, "RECORD_STATUS");
        EVENT_NAMES.put(8234, "LIVE_STREAM_PARAMS");
        EVENT_NAMES.put(8239, "HDR_EV_CHANGE");
        EVENT_NAMES.put(8250, "DETECTED_FACE");
        EVENT_NAMES.put(8256, "TAKE_PHOTO_ON_REC_STATUS");
        EVENT_NAMES.put(8263, "ZOOM");
        EVENT_NAMES.put(8267, "TIME_REC_CNT_DOWN");
        EVENT_NAMES.put(8270, "INTERVAL_REC_INFO");
        EVENT_NAMES.put(8275, "CAM_SUBMODE_CHANGE");
        EVENT_NAMES.put(8279, "DELETE_FILE_RESULT");
        EVENT_NAMES.put(8283, "LED_TASK_STATUS");
        EVENT_NAMES.put(8292, "VIRTUAL_PTZ_MOVEMENT");
        EVENT_NAMES.put(8298, "LIVEPHOTO_SWITCH");
        EVENT_NAMES.put(8302, "PTZ_STATE");
        EVENT_NAMES.put(8305, "STORAGE_LOCATION_CHANGE");
        EVENT_NAMES.put(8311, "TAKE_PICTURE_RESPONSE");
        EVENT_NAMES.put(8313, "BLUETOOTH_STATUS");
        EVENT_NAMES.put(8317, "AF_SCENE_CHANGE");
        EVENT_NAMES.put(8334, "ZOOM_RESET");
        EVENT_NAMES.put(8351, "MEDIA_SAVED");
        EVENT_NAMES.put(20601, "HEARTBEAT");

        OPTION_NAMES.put(11, "BATTERY(observed)");
        OPTION_NAMES.put(12, "LOCAL_TIME");
        OPTION_NAMES.put(13, "TIME_ZONE");
        OPTION_NAMES.put(14, "MUTE");
        OPTION_NAMES.put(15, "SERIAL_NUMBER");
        OPTION_NAMES.put(17, "BUTTON_PRESS_OPTIONS");
        OPTION_NAMES.put(20, "STORAGE_STATE");
        OPTION_NAMES.put(23, "SELF_TIMER");
        OPTION_NAMES.put(27, "TAKE_RAW_PICTURE");
        OPTION_NAMES.put(30, "FIRMWARE_REVISION");
        OPTION_NAMES.put(36, "WIFI_INFO");
        OPTION_NAMES.put(37, "WIFI_CHANNEL_LIST");
        OPTION_NAMES.put(40, "PHOTO_SUB_MODE");
        OPTION_NAMES.put(41, "VIDEO_SUB_MODE");
        OPTION_NAMES.put(48, "CAMERA_TYPE");
        OPTION_NAMES.put(51, "QUALITY_SETTING");
        OPTION_NAMES.put(52, "OVERHEAT_PROTECTION");
        OPTION_NAMES.put(54, "STANDBY_DURATION");
        OPTION_NAMES.put(55, "QUICK_CAPTURE");
        OPTION_NAMES.put(66, "VIDEO_ENCODE_TYPE");
        OPTION_NAMES.put(71, "VIDEO_FOV");
        OPTION_NAMES.put(72, "STILL_FOV");
        OPTION_NAMES.put(76, "FLICKER_GLOBAL");
        OPTION_NAMES.put(88, "CAMERA_LANGUAGE");
        OPTION_NAMES.put(93, "CAMERA_POSTURE");
        OPTION_NAMES.put(97, "BT_WAKEUP_SW");
        OPTION_NAMES.put(100, "RAW10BIT_ENABLE");
        OPTION_NAMES.put(105, "VOICE_CTRL_LANGUAGE");
        OPTION_NAMES.put(106, "VOICE_CTRL_ENABLE");
        OPTION_NAMES.put(109, "AUDIO_WNR_TYPE");
        OPTION_NAMES.put(111, "AUTO_SHUTDOWN_TIME");
        OPTION_NAMES.put(120, "LED_SWITCH");
        OPTION_NAMES.put(121, "BEEP_SWITCH");
        OPTION_NAMES.put(128, "ASSISTIVE_GRID");
        OPTION_NAMES.put(129, "FREEFRAME_GRID");
        OPTION_NAMES.put(133, "DARK_EIS_ENABLE_GLOBAL");
        OPTION_NAMES.put(138, "SHARPNESS_GLOBAL");
        OPTION_NAMES.put(139, "LIGHT_REFRESH_RATE");
        OPTION_NAMES.put(145, "CANCEL_CAPTURE_ENABLE");
        OPTION_NAMES.put(148, "HAND_CONTROL_ENABLE");
        OPTION_NAMES.put(152, "HORIZON_INDICATOR");
        OPTION_NAMES.put(157, "TIME_WATERMARK");
        OPTION_NAMES.put(168, "HORIZON_FLIP");
        OPTION_NAMES.put(176, "STORAGE_STATE_LIST");
        OPTION_NAMES.put(179, "ZOOM_SPEED");
        OPTION_NAMES.put(188, "SELFIE_FOLLOW");
        OPTION_NAMES.put(189, "AI_FEATURE_STATUS");
        OPTION_NAMES.put(190, "AI_FEATURE_SWITCH");
        OPTION_NAMES.put(191, "BLUETOOTH_CURR_INFO");
        OPTION_NAMES.put(192, "BLUETOOTH_MAC_BIND");
    }

    public static String codeName(int code) {
        String n = CODE_NAMES.get(code);
        return n == null ? "" : n;
    }

    public static String eventName(int code) {
        String n = EVENT_NAMES.get(code);
        return n == null ? "" : n;
    }

    public static String optionName(int option) {
        String n = OPTION_NAMES.get(option);
        return n == null ? "?" : n;
    }

    /** On-device codec self-check against frames captured from the camera. */
    public static String selfTest() {
        StringBuilder sb = new StringBuilder();
        int failures = 0;

        String heartbeat = "55 43 44 32 01 0C 05 36 09 00 00 00 79 50 02 FD D5 88 D9 00 00 48 5B A5 48";
        String switchPhoto = "55 43 44 32 01 0C 04 38 10 00 00 00 07 00 02 38 00 00 80 00 00 08 28 12 03 C0 02 00 F2 37 F5 49";
        String getMode = "55 43 44 32 01 0C 04 01 0D 00 00 00 08 00 02 01 00 00 80 00 00 08 28 08 29 DA 0D 88 78";

        for (String[] pair : new String[][]{{heartbeat, "heartbeat"}, {switchPhoto, "switch photo"}, {getMode, "get mode"}}) {
            byte[] frame = parseHex(pair[0]);
            boolean ok = le32(frame, frame.length - 4) == checksum(frame, 0, frame.length - 4)
                    && new Reassembler().feed(frame).size() == 1;
            sb.append(ok ? "PASS " : "FAIL ").append("checksum/parse ").append(pair[1]).append('\n');
            failures += ok ? 0 : 1;
        }

        byte[] built = buildFrame(0x38, 7, 0x38, parseHex("08 28 12 03 C0 02 00"));
        boolean buildOk = Arrays.equals(built, parseHex(switchPhoto));
        sb.append(buildOk ? "PASS " : "FAIL ").append("build switch-photo frame\n");
        failures += buildOk ? 0 : 1;

        byte[] splitFrame = parseHex(getMode);
        Reassembler reassembler = new Reassembler();
        boolean splitOk = reassembler.feed(Arrays.copyOfRange(splitFrame, 0, 9)).isEmpty()
                && reassembler.feed(Arrays.copyOfRange(splitFrame, 9, splitFrame.length)).size() == 1;
        sb.append(splitOk ? "PASS " : "FAIL ").append("split notification reassembly\n");
        failures += splitOk ? 0 : 1;

        boolean idsOk = pbIntsUnpacked(1, Arrays.asList(40, 41)).length == 4;
        sb.append(idsOk ? "PASS " : "FAIL ").append("protobuf builders\n");
        failures += idsOk ? 0 : 1;

        sb.append(failures == 0 ? "ALL PASS" : failures + " FAILURE(S)");
        return sb.toString();
    }
}

