#!/usr/bin/env python3
"""UCD2 BLE probe / lab-log decoder for Insta360 Ace Pro 3.

Two modes:

  * Offline  -- decode logs produced by the Android "Insta360 UCD2 Lab", and
                build/verify raw UCD2 frames (no dependencies).
  * Live     -- connect over BLE (needs `pip install bleak`) and systematically
                sweep the option/code space to discover commands the manual
                does not document yet.

Examples
--------
  python tools/ucd2_probe.py selftest
  python tools/ucd2_probe.py decode lab_log.txt
  python tools/ucd2_probe.py build --code 8 --body "08 28 08 29"
  python tools/ucd2_probe.py gatt --name ABC123
  python tools/ucd2_probe.py recon --name ABC123
  python tools/ucd2_probe.py sweep-options --name ABC123 --start 0 --end 195
  python tools/ucd2_probe.py sweep-photo --name ABC123 --modes 6,7,11,12,21,27
  python tools/ucd2_probe.py sweep-codes --name ABC123 --start 0 --end 260
  python tools/ucd2_probe.py listen --name ABC123 --seconds 120

Live mode writes to BE81 with response, subscribes to BE82, and reassembles
UCD2 frames across notification boundaries.  Every request/notification is
appended to a JSONL file under logs/ so the session can be re-analysed later.
"""

from __future__ import annotations

import argparse
import asyncio
import json
import os
import re
import struct
import sys
import time
from dataclasses import dataclass
from typing import Iterable, Iterator, Optional

# ---------------------------------------------------------------------------
# Protocol constants
# ---------------------------------------------------------------------------

MAGIC = b"UCD2"
PLAIN_HEADER = 12
ENCRYPTED_HEADER = 43
TYPE_MESSAGE = 4
TYPE_MEDIA = 1
TYPE_HEARTBEAT = 5

SERVICE_UUID = "0000be80-0000-1000-8000-00805f9b34fb"
WRITE_UUID = "0000be81-0000-1000-8000-00805f9b34fb"
NOTIFY_UUID = "0000be82-0000-1000-8000-00805f9b34fb"

RESPONSE_OK = 200
RESPONSE_FAIL = 500

# Names for the codes this project has already measured (from
# INSTA360_ACE_PRO_3_BLE_UCD2_PROTOCOL.md).
KNOWN_CODES: dict[int, str] = {
    3: "TAKE_PICTURE",
    4: "START_CAPTURE",
    5: "STOP_CAPTURE",
    7: "SET_OPTIONS",
    8: "GET_OPTIONS",
    9: "SET_PHOTOGRAPHY_OPTIONS",
    10: "GET_PHOTOGRAPHY_OPTIONS",
    15: "GET_CURRENT_CAPTURE_STATUS",
    39: "CHECK_AUTHORIZATION",
    219: "SET_SHUTDOWN",
    240: "ENCRYPT_CAPABILITY_QUERY",
    241: "ENCRYPT_KEY_EXCHANGE",
    20601: "HEARTBEAT (type 5)",
    8195: "BATTERY_UPDATE",
    8197: "SHUTDOWN",
    8201: "CAPTURE_STOPPED",
    8208: "CURRENT_CAPTURE_STATUS",
    8215: "CAM_WIFI_START",
    8250: "DETECTED_FACE",
    8275: "CAM_SUBMODE_CHANGE",
    8351: "MEDIA_SAVED",
}

# The community schema (iliakonnov/insta360-nas, unlicensed, unverified on Ace
# Pro 3) supplies the whole MessageCode namespace.  Only the phone-command range
# is listed here because that is what a remote could plausibly use.  Treat every
# name as a *candidate*: the Ace Pro 3 refuses many of them (see protocol
# manual section 6).
COMMAND_CANDIDATES: dict[int, str] = {
    1: "START_LIVE_STREAM",
    2: "STOP_LIVE_STREAM",
    6: "CANCEL_CAPTURE",
    11: "GET_FILE_EXTRA",
    12: "DELETE_FILES",
    13: "GET_FILE_LIST",
    14: "TAKE_PICTURE_WITHOUT_STORING",
    16: "SET_FILE_EXTRA",
    17: "GET_TIMELAPSE_OPTIONS",
    18: "SET_TIMELAPSE_OPTIONS",
    19: "GET_GYRO",
    20: "SET_TIMELAPSE_PHOTOGRAPHY_OPTIONS",
    21: "GET_TIMELAPSE_PHOTOGRAPHY_OPTIONS",
    22: "START_TIMELAPSE",
    23: "STOP_TIMELAPSE",
    24: "ERASE_SD_CARD",
    25: "CALIBRATE_GYRO",
    26: "SCAN_BT_PERIPHERAL",
    27: "CONNECT_TO_BT_PERIPHERAL",
    28: "DISCONNECT_BT_PERIPHERAL",
    29: "GET_CONNECTED_BT_PERIPHERALS",
    30: "GET_MINI_THUMBNAIL",
    31: "TEST_SD_CARD_SPEED",
    32: "REBOOT_CAMERA",
    33: "OPEN_CAMERA_WIFI",
    34: "CLOSE_CAMERA_WIFI",
    35: "OPEN_IPERF",
    36: "CLOSE_IPERF",
    37: "GET_IPERF_AVERAGE",
    38: "GET_FILEINFO_LIST",
    40: "CANCEL_AUTHORIZATION",
    41: "START_BULLETTIME_CAPTURE",
    42: "SET_SUBMODE_OPTIONS",
    43: "GET_SUBMODE_OPTIONS",
    48: "STOP_BULLETTIME_CAPTURE",
    49: "OPEN_OLED",
    50: "CLOSE_OLED",
    51: "START_HDR_CAPTURE",
    52: "STOP_HDR_CAPTURE",
    53: "UPLOAD_GPS",
    54: "SET_SYNC_CAPTURE_MODE",
    55: "GET_SYNC_CAPTURE_MODE",
    56: "SET_STANDBY_MODE",
    57: "RESTORE_FACTORY_SETTINGS",
    58: "SET_TEMPORARY_OPTIONS_SWITCH",
    59: "GET_TEMPORARY_OPTIONS_SWITCH",
    60: "SET_KEY_TIME_POINT",
    61: "START_TIMESHIFT_CAPTURE",
    62: "STOP_TIMESHIFT_CAPTURE",
    63: "SET_FLOWSTATE_ENABLE",
    64: "GET_FLOWSTATE_ENABLE",
    65: "SET_ACTIVE_SENSOR",
    66: "GET_ACTIVE_SENSOR",
    67: "SET_MULTI_PHOTOGRAPHY_OPTIONS",
    68: "GET_MULTI_PHOTOGRAPHY_OPTIONS",
    69: "START_LOOPRECORDING_CAPTURE",
    70: "STOP_LOOPRECORDING_CAPTURE",
    71: "GET_RECORDING_FILE",
    72: "SET_PTZ_OPTION",
    73: "GET_PTZ_OPTION",
    74: "START_CAPTURE_WITH_PARAM",
    82: "RECORD_RESOLUTION_EFFECTIVE",
    85: "SET_WIFI_SEIZE_ENABLE",
    86: "REQUEST_AUTHORIZATION",
    88: "SELF_TIME_SYNC",
    89: "ENTER_PLAYBACK",
    90: "EXIT_PLAYBACK",
    91: "ENTER_THUMB",
    92: "EXIT_THUMB",
    103: "SET_BUTTON_PRESS_PARAM",
    104: "GET_BUTTON_PRESS_PARAM",
    105: "IFRAME_REQUEST",
    118: "SET_ACCESS_CAMERA_FILE_STATE",
    119: "GET_TIME_REC_CFG",
    121: "GET_PLAYBACK_FILE_NUM",
    122: "START_PRE_REC",
    123: "STOP_PRE_REC",
    124: "SET_TIME_REC_CFG",
    131: "GET_ABNORMAL_CAPTURE",
    132: "START_USBCARD_BACKUP",
    133: "STOP_USBCARD_BACKUP",
    134: "USBCARD_FORMAT",
    145: "START_CAMERA_LIVE_RECORD",
    146: "STOP_CAMERA_LIVE_RECORD",
    155: "SET_PRE_REC_TIME",
    156: "HIGHLIGHT_REC_TIME",
    157: "DARK_EIS_STATUS",
    164: "PAUSE_RECORDING",
    165: "SET_MAIN_STORAGE",
    166: "GET_STORAGE",
    168: "STOP_TAKE_PICTURE",
    170: "SET_ZOOM",
    171: "GET_ZOOM",
    176: "SET_FAVORITE",
    189: "LIVE_CTRL",
    191: "GET_INTERVALREC_CFG",
    192: "SET_INTERVALREC_CFG",
    193: "INTERVALREC_REC_START_STOP",
    194: "INTERVALREC_REC_CANCEL_CMD",
    196: "PLAYBACK_SEEK_PAUSE",
    198: "GET_INTERVAL_RECORD_STATUS",
    208: "TRACK_USER_OPS",
    210: "SET_GET_CAPTURE_TIME_INFO",
    213: "CTRL_PRE_RECORD",
    214: "SYNCTIME_ACCURATE",
    216: "GET_CAMERA_PARAMS_JSON",
    220: "PHONE_INFO",
    226: "GIMBAL_CONTROL",
    227: "GET_REC_RESULT_CACHE",
    228: "GET_PHOTO_RESULT_CACHE",
    229: "SINGLE_HOST_CTRL_INFO",
    230: "OPEN_TRACKING",
    231: "CLOSE_TRACKING",
    232: "FORMAT_STORAGE",
    234: "CANCEL_ANGLE_FIXED",
    237: "OPEN_TRACKING_WITH_RECT",
    238: "CANCEL_TRACKING",
    239: "GET_PTZ_TRACK_STATE",
    242: "GET_FIRMWARE_VERSIONS",
    243: "SWITCH_TRACK_TARGET",
    244: "SET_PRESET_COMPOSITION",
    245: "GET_PRESET_COMPOSITION",
    246: "START_TRACK_AUTO_DETECT",
}

NOTIFICATION_NAMES: dict[int, str] = {
    8194: "CAPTURE_AUTO_SPLIT",
    8195: "BATTERY_UPDATE",
    8196: "BATTERY_LOW",
    8197: "SHUTDOWN",
    8198: "STORAGE_UPDATE",
    8199: "STORAGE_FULL",
    8201: "CAPTURE_STOPPED",
    8202: "TAKE_PICTURE_STATE_UPDATE",
    8204: "PHONE_INSERT",
    8208: "CURRENT_CAPTURE_STATUS",
    8209: "AUTHORIZATION_RESULT",
    8210: "TIMELAPSE_STATUS_UPDATE",
    8214: "CAM_TEMPERATURE_VALUE",
    8215: "CAM_WIFI_START",
    8220: "EXPOSURE_UPDATE",
    8230: "RECORD_STATUS",
    8234: "UPDATE_LIVE_STREAM_PARAMS",
    8239: "HDR_EV_CHANGE",
    8240: "HEARTBEAT_TICKING",
    8250: "DETECTED_FACE",
    8256: "SUPPORT_TAKE_PHOTO_ON_REC_STATUS",
    8263: "ZOOM",
    8267: "TIME_REC_CNT_DOWN",
    8269: "WIND_NOISE_VOL",
    8270: "INTERVAL_REC_INFO",
    8271: "INTERVAL_REC_RESULT",
    8275: "CAM_SUBMODE_CHANGE",
    8279: "DELETE_FILE_RESULT",
    8283: "LED_TASK_STATUS",
    8285: "USER_TAKEOVER",
    8292: "VIRTUAL_PTZ_MOVEMENT_STATUS",
    8298: "LIVEPHOTO_SWITCH_STATUS",
    8299: "MACROLENS_SWITCH",
    8302: "PTZ_STATE",
    8305: "STORAGE_LOCATION_CHANGE",
    8311: "TAKE_PICTURE_RESPONSE",
    8313: "BLUETOOTH_STATUS",
    8317: "AF_SCENE_CHANGE",
    8334: "ZOOM_RESET (observed)",
    8351: "MEDIA_SAVED (observed)",
}

# Device option ids (OptionType) that a remote/desktop UI might expose.
OPTION_NAMES: dict[int, str] = {
    0: "OPTION_UNKNOWN",
    1: "VIDEO_RESOLUTION",
    2: "PHOTO_SIZE",
    3: "VIDEO_BITRATE",
    4: "AUDIO_BITRATE",
    5: "AUDIO_SAMPLERATE",
    7: "CAPTURE_TIME_LIMIT",
    8: "GPS_TIMEOUT",
    9: "REMAINING_CAPTURE_TIME",
    10: "REMAINING_PICTURES",
    11: "BATTERY (observed)",
    12: "LOCAL_TIME",
    13: "TIME_ZONE",
    14: "MUTE",
    15: "SERIAL_NUMBER",
    16: "UUID",
    17: "BUTTON_PRESS_OPTIONS",
    19: "ACTIVATE_TIME",
    20: "STORAGE_STATE",
    21: "LENS_INDEX",
    22: "MEDIA_OFFSET",
    23: "SELF_TIMER",
    24: "GYRO_SAMPLE_RATE",
    27: "TAKE_RAW_PICTURE",
    28: "GAMMA_MODE",
    29: "MEDIA_TIME",
    30: "FIRMWAREREVISION",
    31: "SYS_ADOPTION",
    32: "CPU_TYPE",
    36: "WIFI_INFO",
    37: "WIFI_CHANNEL_LIST",
    38: "AUTHORIZATION_ID",
    40: "PHOTO_SUB_MODE",
    41: "VIDEO_SUB_MODE",
    42: "SECOND_STREAM_RES",
    43: "WIFI_STATUS",
    48: "CAMERA_TYPE",
    49: "BT_REMOTE_VERSION",
    50: "BT_REMOTE_TYPE",
    51: "QUALITY_SETTING",
    52: "OVERHEAT_PROTECTION",
    53: "CALIBRATION_ORIENTATION",
    54: "STANDBY_DURATION",
    55: "QUICK_CAPTURE_ENABLE",
    56: "BT_MAC_ADDR",
    57: "TELEVISION_SYSTEM",
    65: "INTERNAL_FLOWSTATE",
    66: "VIDEO_ENCODE_TYPE",
    67: "SENSOR_INFO",
    68: "IS_SELFIE",
    71: "VIDEO_FOV",
    72: "STILL_FOV",
    76: "FLICKER_GLOBAL",
    77: "TEMP_VALUE",
    84: "HW_TYPE",
    87: "PTZ_CTRL",
    88: "CAMERA_LANGUAGE",
    89: "HW_BLE_VERSION",
    93: "CAMERA_POSTURE",
    94: "FACTORY_MODE_STATUS",
    97: "BT_WAKEUP_SW",
    100: "RAW10BIT_ENABLE",
    101: "SENSOR_TEMP_VALUE",
    105: "VOICE_CTRL_LANGUAGE",
    106: "VOICE_CTRL_ENABLE",
    107: "MAIN_MODE",
    108: "AUDIO_RECODER_ENABLE",
    109: "AUDIO_WNR_TYPE",
    110: "OTA_PKG_VERSION",
    111: "AUTO_SHUTDOWN_TIME",
    112: "APP_LIVE_VIEW_STATUS",
    113: "CAMERA_BITRATE_TYPE",
    118: "WIFI_WORKING_STATUS",
    120: "LED_SWITCH",
    121: "BEEP_SWITCH",
    128: "ASSISTIVE_GRID",
    129: "FREEFRAME_GRID",
    130: "RC_CONN_INFO",
    133: "DARK_EIS_ENABLE_GLOBAL",
    135: "INTERNAL_SPLICING",
    138: "SHARPNESS_GLOBAL",
    139: "LIGHT_REFRESH_RATE",
    140: "RF_RSSI",
    141: "FINDMY_ENABLE",
    145: "CANCEL_CAPTURE_ENABLE",
    148: "HAND_CONTROL_ENABLE",
    151: "CHILD_MODE",
    152: "HORIZON_INDICATOR_ENABLE",
    155: "HAS_CRASH",
    157: "TIME_WATERMARK_SWITCH",
    158: "DASHCAM_INFO",
    165: "LIVE_BROADCAST_STATUS",
    168: "HORIZON_FILP_ENABLE",
    176: "STORAGE_STATE_LIST",
    179: "ZOOM_SPEED",
    184: "BLUETOOTH_OPERATE",
    188: "SELFIE_FOLLOW_SWITCH",
    189: "AI_FEATURE_STATUS_LIST",
    190: "AI_FEATURE_SWITCH_CTRL",
    192: "BLUETOOTH_MAC_BIND",
}

PHOTO_OPTION_NAMES: dict[int, str] = {
    3: "CONTRAST",
    4: "SATURATION",
    5: "HUE",
    6: "SHARPNESS",
    7: "EXPOSURE_BIAS",
    8: "EXPOSURE_MODE",
    11: "AE_METER_MODE",
    13: "WHITE_BALANCE",
    14: "FLICKER",
    20: "STILL_EXPOSURE_OPTIONS",
    21: "VIDEO_EXPOSURE_OPTIONS",
    24: "VIDEO_ISO_TOP_LIMIT",
    25: "RAW_CAPTURE_TYPE",
    26: "PHOTOGRAPHY_SELF_TIMER",
    27: "AEB_CAPTURE_NUM",
    29: "RECORD_DURATION",
    30: "PHOTO_SIZE_ID",
    31: "RECORD_RESOLUTION",
    32: "PHOTO_GRAPHY_BITRATE",
    33: "FOV_TYPE",
    34: "FLOWSTATE_BASE_TYPE",
    35: "COLOR_MODE",
    36: "RES_REC_LIMIT",
    37: "ACCELERATE_FREQUENCY",
    39: "WHITE_BALANCE_VALUE",
    40: "PHOTO_RESOLUTION",
    42: "DARK_EIS_ENABLE",
    43: "FLOWSTATE_LEVEL",
    44: "BURST_CAPTURE_NUM",
    46: "METERING_ENABLE",
    48: "PRESET_MODE",
    53: "ZOOM_SCALE",
    54: "MAX_REC_TIME",
    56: "STARLAPSE_EXPORT_TYPE",
    57: "TIMESHIFT_NORMAL_SPEED",
    58: "VIDEO_FLOWSTATE_BASE_TYPE",
    59: "DOUBLE_ZOOM",
    62: "VIDEO_SELFIE_MODE",
    63: "HDR_SWITCH_STATUS",
    64: "LIVE_RTMP_ENABLE_AUTO_BITRATE",
    65: "LIVE_RTMP_PREFER_VIDEO_BITRATE",
    66: "LIVE_RTMP_PREFER_AUDIO_BITRATE",
    67: "LIVE_RTMP_VIDEO_ENCODER",
    68: "LIVE_RTMP_AUDIO_ENCODER",
    69: "LIVE_RTMP_PLANTFORM",
    70: "FLOWSTATE_HORIZON_ENABLE",
    71: "PURE_VIDEO_ENHANC_TYPE",
    72: "I_LOG_SWITCH",
    73: "COLOR_RECOVERY_SWITCH",
    77: "PHOTO_HDR_TYPE",
    82: "TRACKING_RESET",
    83: "FACE_OPTIMIZE_MODE",
    85: "LIVEPHOTO_MODE",
    86: "P3_SWITCH",
    88: "MACROLENS_SWITCH",
    89: "BEAUTY_SWITCH",
    90: "CAPTURE_BEAUTY_PARAM",
    91: "GIMBAL_OPTIONS",
    92: "GIMBAL_STATUS",
    93: "AF_MODE_TYPE",
    96: "SELFIE_MIRROR_SWITCH",
    97: "AUTO_TRACKING_SWITCH",
    98: "GIMBAL_PANO_TYPE",
    100: "IQ_3A_MODE",
    101: "FOVC_SWITCH",
    102: "BLUE_LEVEL",
    103: "NOISE_LEVEL",
    104: "GAMMA_MODE_LEVEL",
    107: "TOUCH_AF_SUBSCRIBE",
    109: "ACTIONVIEW_SWITCH",
    111: "BORDER_STYLE",
}

# Codes that may destructively change camera state when fired with an empty body.
# `sweep-codes` skips these unless the operator asks for them explicitly.
DANGEROUS_CODES: dict[int, str] = {
    1: "starts live stream", 2: "stops live stream",
    3: "takes a picture", 4: "starts recording", 5: "stops recording",
    6: "cancels capture", 12: "deletes files if body has URIs",
    22: "starts timelapse", 23: "stops timelapse",
    24: "erases SD card", 32: "reboots camera",
    33: "opens camera Wi-Fi", 34: "closes camera Wi-Fi",
    41: "starts bullet-time", 48: "stops bullet-time",
    51: "starts HDR capture", 52: "stops HDR capture",
    56: "standby", 57: "factory reset",
    61: "starts TimeShift", 62: "stops TimeShift",
    69: "starts loop recording", 70: "stops loop recording",
    74: "starts capture with params", 86: "requests authorization",
    89: "enters playback", 90: "exits playback",
    122: "starts pre-record", 123: "stops pre-record",
    134: "formats USB card", 164: "pauses recording",
    168: "stops picture", 170: "sets zoom",
    176: "sets favorite", 193: "interval-rec start/stop",
    219: "shuts camera down", 232: "formats storage",
    240: "crypto query", 241: "crypto key exchange",
}

# FunctionMode ids from the community schema (verified subset marked).
FUNCTION_MODES: dict[int, str] = {
    2: "MOBILE_TIMELAPSE",
    6: "NORMAL_IMAGE",
    7: "NORMAL_VIDEO",
    11: "TIMELAPSE",
    12: "TIMESHIFT",
    16: "FREEFRAME",
    17: "LOOP_RECORDING",
    21: "SLOWMOTION_VIDEO",
    27: "PURE_VIDEO",
    67: "GIMBAL_PANO_IMAGE",
}

# ---------------------------------------------------------------------------
# UCD2 framing and checksum
# ---------------------------------------------------------------------------


def _make_table() -> list[int]:
    table = []
    for i in range(256):
        word = i << 24
        for _ in range(8):
            word = ((word << 1) ^ 0x04C11DB7) & 0xFFFFFFFF if word & 0x80000000 else (word << 1) & 0xFFFFFFFF
        table.append(word)
    return table


CRC_TABLE = _make_table()


def checksum(data: bytes) -> int:
    """Insta360 word-fed CRC: init 0xFFFFFFFF, 4 MSB-first table rounds/byte."""
    word = 0xFFFFFFFF
    for byte in data:
        word ^= byte
        word = (
            (((word << 8) & 0xFFFFFFFF) ^ CRC_TABLE[(word >> 24) & 0xFF])
        )
        word = (
            (((word << 8) & 0xFFFFFFFF) ^ CRC_TABLE[(word >> 24) & 0xFF])
        )
        word = (
            (((word << 8) & 0xFFFFFFFF) ^ CRC_TABLE[(word >> 24) & 0xFF])
        )
        word = (
            (((word << 8) & 0xFFFFFFFF) ^ CRC_TABLE[(word >> 24) & 0xFF])
        )
    return word


def build_frame(seq: int, code: int, mid: int, body: bytes = b"") -> bytes:
    """Build a plaintext UCD2 type-4 request frame (request bit preset)."""
    payload = struct.pack("<HBIH", code, 2, ((mid & 0x3FFFFFFF) | 0x80000000), 0) + body
    header = MAGIC + bytes((1, PLAIN_HEADER, TYPE_MESSAGE, seq & 0xFF)) + struct.pack("<I", len(payload))
    frame = header + payload
    return frame + struct.pack("<I", checksum(frame))


@dataclass
class Frame:
    raw: bytes
    version: int
    header_length: int
    frame_type: int
    sequence: int
    payload: bytes

    @property
    def encrypted(self) -> bool:
        return self.header_length == ENCRYPTED_HEADER

    def message(self) -> Optional["Message"]:
        if self.frame_type != TYPE_MESSAGE or self.encrypted or len(self.payload) < 9:
            return None
        code, content, mid, reserved = struct.unpack("<HBIH", self.payload[:9])
        return Message(code, content, mid & 0x3FFFFFFF, mid & 0xC0000000, reserved, self.payload[9:])

    @property
    def code(self) -> int:
        msg = self.message()
        if msg:
            return msg.code
        return 0


@dataclass
class Message:
    code: int
    content_type: int
    message_id: int
    flags: int
    reserved: int
    body: bytes


def parse_frames(data: bytes) -> Iterator[Frame]:
    """Yield complete UCD2 frames found in a byte stream (skips garbage)."""
    offset = 0
    size = len(data)
    while offset + PLAIN_HEADER <= size:
        start = data.find(MAGIC, offset)
        if start < 0:
            return
        if start + PLAIN_HEADER > size:
            return
        header_length = data[start + 5]
        if data[start + 4] != 1 or header_length not in (PLAIN_HEADER, ENCRYPTED_HEADER):
            offset = start + 1
            continue
        payload_length = struct.unpack("<I", data[start + 8:start + 12])[0]
        total = header_length + payload_length + 4
        if total < header_length + 4 or start + total > size:
            offset = start + 1
            continue
        frame_bytes = data[start:start + total]
        if checksum(frame_bytes[:-4]) != struct.unpack("<I", frame_bytes[-4:])[0]:
            offset = start + 1
            continue
        yield Frame(
            raw=frame_bytes,
            version=frame_bytes[4],
            header_length=header_length,
            frame_type=frame_bytes[6],
            sequence=frame_bytes[7],
            payload=frame_bytes[header_length:header_length + payload_length],
        )
        offset = start + total


# ---------------------------------------------------------------------------
# Minimal protobuf codec (generic dump + builders)
# ---------------------------------------------------------------------------


def put_varint(out: bytearray, value: int) -> None:
    value = int(value)
    if value < 0:
        value &= (1 << 64) - 1
    while value >= 0x80:
        out.append((value & 0x7F) | 0x80)
        value >>= 7
    out.append(value)


def tag_bytes(number: int, wire: int) -> bytes:
    out = bytearray()
    put_varint(out, (number << 3) | wire)
    return bytes(out)


def pb_int(number: int, value: int) -> bytes:
    out = bytearray(tag_bytes(number, 0))
    put_varint(out, value)
    return bytes(out)


def pb_bytes(number: int, value: bytes) -> bytes:
    out = bytearray(tag_bytes(number, 2))
    put_varint(out, len(value))
    out += value
    return bytes(out)


def pb_double(number: int, value: float) -> bytes:
    return tag_bytes(number, 1) + struct.pack("<d", value)


def zigzag32(value: int) -> int:
    return ((value << 1) ^ (value >> 31)) & 0xFFFFFFFF


def pb_sint32(number: int, value: int) -> bytes:
    return pb_int(number, zigzag32(value))


def read_varint(data: bytes, offset: int) -> tuple[int, int]:
    value = 0
    for shift in range(0, 70, 7):
        if offset >= len(data):
            raise ValueError("truncated varint")
        byte = data[offset]
        offset += 1
        if shift == 63 and byte > 1:
            raise ValueError("varint overflow")
        value |= (byte & 0x7F) << shift
        if not byte & 0x80:
            return value, offset
    raise ValueError("varint overflow")


@dataclass
class PbField:
    number: int
    wire: int
    value: object


def pb_fields(data: bytes) -> list[PbField]:
    fields: list[PbField] = []
    offset = 0
    while offset < len(data):
        tagged, offset = read_varint(data, offset)
        number, wire = tagged >> 3, tagged & 7
        if number <= 0:
            raise ValueError("invalid field number")
        if wire == 0:
            value, offset = read_varint(data, offset)
        elif wire == 1:
            if offset + 8 > len(data):
                raise ValueError("truncated fixed64")
            value = data[offset:offset + 8]
            offset += 8
        elif wire == 2:
            size, offset = read_varint(data, offset)
            if offset + size > len(data):
                raise ValueError("truncated bytes field")
            value = data[offset:offset + size]
            offset += size
        elif wire == 5:
            if offset + 4 > len(data):
                raise ValueError("truncated fixed32")
            value = data[offset:offset + 4]
            offset += 4
        else:
            raise ValueError(f"unsupported wire type {wire}")
        fields.append(PbField(number, wire, value))
    return fields


def _printable(data: bytes) -> bool:
    return len(data) >= 4 and all(32 <= b < 127 for b in data)


def _packed_ints(data: bytes) -> Optional[list[int]]:
    values: list[int] = []
    offset = 0
    try:
        while offset < len(data):
            value, offset = read_varint(data, offset)
            values.append(value)
    except ValueError:
        return None
    return values


def _looks_like_packed_ids(data: bytes) -> Optional[list[int]]:
    """Field 1 of a GetOptions/GetPhotographyOptions reply is a packed id list."""
    if len(data) < 2 or len(data) > 64 or _printable(data):
        return None
    values = _packed_ints(data)
    if not values or len(values) < 2:
        return None
    if any(value > 1023 for value in values):
        return None
    return values


def fmt_field(field: PbField, indent: str, depth: int) -> list[str]:
    lines: list[str] = []
    if field.wire == 0:
        lines.append(f"{indent}{field.number}: {field.value}")
    elif field.wire == 1:
        raw = field.value
        double = struct.unpack("<d", raw)[0]
        lines.append(f"{indent}{field.number}: 0x{int.from_bytes(raw, 'little'):016x} (double {double:g})")
    elif field.wire == 5:
        raw = field.value
        lines.append(f"{indent}{field.number}: 0x{int.from_bytes(raw, 'little'):08x} (float {struct.unpack('<f', raw)[0]:g})")
    else:
        data = field.value
        packed = _looks_like_packed_ids(data) if field.number == 1 else None
        if packed is not None:
            lines.append(f"{indent}1: [{', '.join(str(v) for v in packed)}] (packed ids)")
            return lines
        nested = None
        if depth < 4 and data and not _printable(data):
            try:
                nested = pb_fields(data)
                if not nested:
                    nested = None
            except ValueError:
                nested = None
        if nested is not None:
            lines.append(f"{indent}{field.number}: {{")
            for child in nested:
                lines.extend(fmt_field(child, indent + "  ", depth + 1))
            lines.append(f"{indent}}}")
        elif _printable(data):
            lines.append(f"{indent}{field.number}: \"{data.decode('ascii', 'replace')}\"")
        else:
            lines.append(f"{indent}{field.number}: {data.hex(' ')}")
    return lines


def dump_pb(data: bytes) -> str:
    try:
        fields = pb_fields(data)
    except ValueError as exc:
        return f"<invalid protobuf: {exc}> {data.hex(' ')}"
    if not fields:
        return "{}"
    lines: list[str] = []
    for field in fields:
        lines.extend(fmt_field(field, "", 0))
    return "\n".join(lines)


def summarize_pb(data: bytes) -> str:
    """One-line protobuf summary: `f1=7 f2={4:1} f3="text"`."""
    try:
        fields = pb_fields(data)
    except ValueError:
        return f"raw({data.hex(' ')})"
    parts = []
    for field in fields:
        if field.wire == 0:
            parts.append(f"f{field.number}={field.value}")
        elif field.wire == 1:
            parts.append(f"f{field.number}=dbl({struct.unpack('<d', field.value)[0]:g})")
        elif field.wire == 5:
            parts.append(f"f{field.number}=flt({struct.unpack('<f', field.value)[0]:g})")
        else:
            if _printable(field.value):
                parts.append(f'f{field.number}="{field.value.decode("ascii")}"')
                continue
            packed = _looks_like_packed_ids(field.value) if field.number == 1 else None
            if packed is not None:
                parts.append(f"f1=[{','.join(str(v) for v in packed)}]")
                continue
            try:
                nested = pb_fields(field.value)
            except ValueError:
                nested = []
            if nested:
                inner = ", ".join(
                    f"{n.number}={n.value}" if n.wire == 0 else
                    f"{n.number}=dbl({struct.unpack('<d', n.value)[0]:g})" if n.wire == 1 else
                    f'{n.number}="{n.value.decode("ascii")}"' if n.wire == 2 and _printable(n.value) else
                    f"{n.number}=bytes({len(n.value)})"
                    for n in nested
                )
                parts.append(f"f{field.number}{{{inner}}}")
            elif field.value:
                parts.append(f"f{field.number}=bytes({field.value.hex(' ')})")
            else:
                parts.append(f"f{field.number}=<>")
    return " ".join(parts)


# ---------------------------------------------------------------------------
# Offline: decode lab-tool logs
# ---------------------------------------------------------------------------

LOG_LINE = re.compile(r"^\[(?P<ts>[0-9:.]+)\]\s+\[(?P<dir>TX|RX|INFO|WARN|ERR)\](?P<rest>.*)$")
HEX_IN_LINE = re.compile(r"HEX:\s*((?:[0-9A-Fa-f]{2}\s*)+)")


@dataclass
class LogEntry:
    ts: str
    direction: str
    label: str
    data: bytes


def parse_lab_log(text: str) -> list[LogEntry]:
    entries: list[LogEntry] = []
    for line in text.splitlines():
        match = LOG_LINE.match(line.strip())
        if not match:
            continue
        direction = match.group("dir")
        if direction not in ("TX", "RX"):
            continue
        rest = match.group("rest")
        hex_match = HEX_IN_LINE.search(rest)
        if not hex_match:
            continue
        data = bytes.fromhex(hex_match.group(1).replace(" ", ""))
        label = rest.split("|")[0].strip()
        if direction == "RX":
            label = re.sub(r"^收到回包\s*\[[0-9A-Fa-f]+\]\s*", "", label).strip()
        else:
            label = re.sub(r"\[[0-9A-Fa-f]{4}\]\s*$", "", label).strip()
        entries.append(LogEntry(match.group("ts"), direction, label, data))
    return entries


def legacy_decoded(data: bytes) -> Optional[dict]:
    """Reproduce what the old 16-byte-header parser thinks an RX frame is."""
    if len(data) < 16:
        return None
    return {
        "length": int.from_bytes(data[0:4], "little"),
        "code": data[7] | (data[8] << 8),
        "seq": data[10] | (data[11] << 8),
    }


def decode_log(path: str, verbose: bool = False) -> int:
    with open(path, "r", encoding="utf-8-sig", errors="replace") as handle:
        entries = parse_lab_log(handle.read())
    if not entries:
        print(f"no TX/RX hex lines found in {path}")
        return 1

    print(f"# Lab log re-decode: {os.path.basename(path)}")
    print(f"entries with hex: {len(entries)}\n")

    tx_legacy = tx_ucd2 = tx_other = 0
    rx_stream = bytearray()
    frames: list[tuple[str, Frame]] = []
    rx_raw_count = 0
    checksum_bad = 0

    for entry in entries:
        if entry.direction == "TX":
            if entry.data.startswith(MAGIC):
                tx_ucd2 += 1
            elif len(entry.data) >= 8 and int.from_bytes(entry.data[0:4], "little") == len(entry.data):
                # Header16 family: u32 total length prefix, no UCD2 magic.
                tx_legacy += 1
            else:
                tx_other += 1
            continue
        rx_raw_count += 1
        rx_stream += entry.data

    for frame in parse_frames(bytes(rx_stream)):
        frames.append((f"frame{len(frames)}", frame))

    print("## TX side (what the lab actually sent)")
    print(f"  legacy length-prefixed frames : {tx_legacy}")
    print(f"  UCD2 frames                   : {tx_ucd2}")
    if tx_other:
        print(f"  unclassified frames           : {tx_other}")
    if tx_legacy and not tx_ucd2:
        print("  -> every write used the dead X-series Header16 protocol; the camera")
        print("     accepts the ATT write and silently drops the payload. This is why")
        print("     no command response appears anywhere in the log.\n")

    print("## RX side")
    print(f"  notifications          : {rx_raw_count}")
    print(f"  valid UCD2 frames      : {len(frames)}")
    codes: dict[int, int] = {}
    types: dict[int, int] = {}
    for _, frame in frames:
        types[frame.frame_type] = types.get(frame.frame_type, 0) + 1
        if frame.frame_type == TYPE_MESSAGE:
            codes[frame.code] = codes.get(frame.code, 0) + 1
        elif frame.frame_type == TYPE_HEARTBEAT:
            codes[20601] = codes.get(20601, 0) + 1

    for code, count in sorted(codes.items()):
        name = KNOWN_CODES.get(code) or NOTIFICATION_NAMES.get(code) or COMMAND_CANDIDATES.get(code) or "?"
        kind = "heartbeat" if code == 20601 else ("response" if code in (200, 500) else "notification/cmd")
        print(f"  code {code:>5} x{count:<3} {name}  [{kind}]")

    print("\n  frame types: " + ", ".join(f"type{t}=x{c}" for t, c in sorted(types.items())))

    # Heartbeat sequencing detail: proves the lab's "Code" column is byte 7.
    beat_frames = [f for _, f in frames if f.frame_type == TYPE_HEARTBEAT]
    if beat_frames:
        print(f"\n## Heartbeat analysis ({len(beat_frames)} frames)")
        seqs = [f.sequence for f in beat_frames]
        print(f"  sequence bytes: {seqs[0]:#04x} .. {seqs[-1]:#04x}, unique={len(set(seqs))}")
        gaps = sum(1 for a, b in zip(seqs, seqs[1:]) if (b - a) % 256 != 1)
        print(f"  sequence breaks: {gaps} (0 = perfect 1 Hz stream)")
        print("  payload after header: " + beat_frames[0].payload.hex(" "))
        print("  NOTE: the lab UI printed 'Code=0x%02X' from byte 7 = the sequence byte,"
              % (seqs[0] & 0xFF))
        print("        and 'Len=%d' (0x%08X) from bytes 0..3, i.e. the little-endian"
              % (int.from_bytes(MAGIC, "little"), int.from_bytes(MAGIC, "little")))
        print("        value of ASCII 'UCD2'. Both columns are parser artefacts of the")
        print("        legacy 16-byte layout; the real code at offset 12..13 is 0x5079")
        print("        (20601) in every frame.")

    if verbose:
        print("\n## Per-frame dump")
        for label, frame in frames:
            msg = frame.message()
            if frame.frame_type == TYPE_HEARTBEAT:
                print(f"  {label} type=5 seq=0x{frame.sequence:02x} payload={frame.payload.hex(' ')}")
                continue
            if not msg:
                continue
            print(
                f"  {label} type={frame.frame_type} seq=0x{frame.sequence:02x} "
                f"code={msg.code} mid=0x{msg.message_id:08x} body={msg.body.hex(' ') or '(empty)'}"
            )

    # A last, harsher check: are any TX frames UCD2 with a bad checksum?
    for entry in entries:
        if entry.direction == "TX" and entry.data.startswith(MAGIC):
            if len(entry.data) >= 16 and checksum(entry.data[:-4]) != int.from_bytes(entry.data[-4:], "little"):
                checksum_bad += 1
                print(f"  WARNING: TX frame at {entry.ts} has a bad checksum")
    if checksum_bad:
        print(f"  {checksum_bad} bad TX checksums")

    print("\n## Verdict")
    if frames and all(f.frame_type == TYPE_HEARTBEAT for _, f in frames):
        print("  The camera was alive and streaming heartbeats, but not one command was")
        print("  understood. This log contains zero new protocol evidence: it only confirms")
        print("  that the legacy frame format is ignored on this firmware.")
    return 0


# ---------------------------------------------------------------------------
# Offline: frame builder CLI
# ---------------------------------------------------------------------------


def cmd_build(args: argparse.Namespace) -> int:
    body = bytes.fromhex(args.body.replace(" ", "")) if args.body else b""
    frame = build_frame(args.seq, args.code, args.mid, body)
    print(f"code={args.code} mid={args.mid} seq={args.seq} body={body.hex(' ') or '(empty)'}")
    print(f"frame ({len(frame)}B): {frame.hex(' ').upper()}")
    print(f"checksum: {frame[-4:].hex(' ').upper()} (LE of 0x{checksum(frame[:-4]):08X})")
    note = DANGEROUS_CODES.get(args.code)
    if note:
        print(f"WARNING: code {args.code} is classified as state-changing ({note})")
    return 0


# ---------------------------------------------------------------------------
# Live BLE client (bleak)
# ---------------------------------------------------------------------------


class Camera:
    def __init__(self, name: Optional[str], address: Optional[str], timeout: float = 1.5,
                 log_dir: str = "logs", verbose: bool = False):
        self.name_filter = (name or "").lower()
        self.address = address
        self.timeout = timeout
        self.log_dir = log_dir
        self.verbose = verbose
        self.client = None
        self.buffer = bytearray()
        self.seq = 0
        self.mid = 1
        self.pending: dict[int, asyncio.Future] = {}
        self.notifications: list[dict] = []
        self.jsonl = None

    # -- logging ----------------------------------------------------------
    def _open_log(self, tag: str) -> None:
        os.makedirs(self.log_dir, exist_ok=True)
        path = os.path.join(self.log_dir, f"ucd2_{tag}_{time.strftime('%Y%m%d_%H%M%S')}.jsonl")
        self.jsonl = open(path, "w", encoding="utf-8")
        print(f"[log] {path}")

    def _record(self, direction: str, frame: Optional[Frame], note: str = "", extra: Optional[dict] = None) -> None:
        if not self.jsonl:
            self._open_log("session")
        if not self.jsonl:
            return
        row = {"t": round(time.time(), 3), "dir": direction, "note": note}
        if frame is not None:
            msg = frame.message()
            row.update({
                "type": frame.frame_type,
                "seq": frame.sequence,
                "raw": frame.raw.hex(" "),
            })
            if msg:
                row.update({
                    "code": msg.code,
                    "mid": msg.message_id,
                    "body": msg.body.hex(" "),
                    "decoded": summarize_pb(msg.body),
                })
        if extra:
            row.update(extra)
        self.jsonl.write(json.dumps(row, ensure_ascii=False) + "\n")
        self.jsonl.flush()

    # -- connection -------------------------------------------------------
    async def find_device(self):
        from bleak import BleakScanner

        print("[scan] looking for BE80 advertiser or Insta360 name...")
        devices = await BleakScanner.discover(timeout=8.0)
        candidates = []
        for device in devices:
            name = (device.name or "")
            blob = " ".join(device.metadata.get("uuids", [])) if getattr(device, "metadata", None) else ""
            hay = f"{name} {device.address} {blob}".lower()
            if self.address and device.address.lower() == self.address.lower():
                candidates.append(device)
            elif self.name_filter and self.name_filter in hay:
                candidates.append(device)
            elif "be80" in hay or "insta360" in hay or "ace pro" in hay:
                candidates.append(device)
        if self.address and not candidates:
            print(f"[scan] address {self.address} not seen; trying a direct connect anyway")
            return self.address
        if not candidates:
            print("[scan] no camera found. Is it powered on and awake?")
            for device in devices:
                print(f"       saw {device.address}  {device.name or ''}")
            return None
        candidates.sort(key=lambda d: (self.name_filter not in (d.name or "").lower(), d.address))
        chosen = candidates[0]
        print(f"[scan] using {chosen.address}  {chosen.name or '(no name)'}  rssi={getattr(chosen, 'rssi', '?')}")
        return chosen

    async def connect(self) -> bool:
        try:
            from bleak import BleakClient  # noqa: F401
        except ModuleNotFoundError:
            print("live mode needs bleak:  python -m pip install bleak")
            return False

        target = await self.find_device()
        if target is None:
            return False
        self.client = BleakClient(target, timeout=15.0)
        await self.client.connect()
        print(f"[ble] connected={self.client.is_connected}")
        try:
            await self.client.start_notify(NOTIFY_UUID, self._on_notify)
            print("[ble] subscribed BE82")
        except Exception as exc:  # noqa: BLE001 - surface any GATT failure
            print(f"[ble] subscribe failed: {exc}")
            return False
        # Let the camera's first frame/heartbeat arrive.
        await asyncio.sleep(0.8)
        return True

    def _on_notify(self, _char, data: bytearray) -> None:
        self.buffer += bytes(data)
        for frame in parse_frames(bytes(self.buffer)):
            # Drop everything up to and including the frame we just parsed.
            index = bytes(self.buffer).find(frame.raw)
            if index >= 0:
                del self.buffer[:index + len(frame.raw)]
            self._dispatch(frame)
        # Guard against unbounded growth on a corrupt stream.
        if len(self.buffer) > 8192:
            self.buffer.clear()

    def _dispatch(self, frame: Frame) -> None:
        self._record("rx", frame)
        msg = frame.message()
        if self.verbose:
            if msg:
                print(f"  < code={msg.code} mid={msg.message_id} {summarize_pb(msg.body)}")
            elif frame.frame_type == TYPE_HEARTBEAT:
                print(f"  < heartbeat seq={frame.sequence}")
        if msg and msg.code >= 8192:
            self.notifications.append({
                "code": msg.code,
                "name": NOTIFICATION_NAMES.get(msg.code, "?"),
                "mid": msg.message_id,
                "body": msg.body,
                "decoded": summarize_pb(msg.body),
            })
            return
        if msg and msg.message_id in self.pending and not self.pending[msg.message_id].done():
            self.pending[msg.message_id].set_result(msg)

    async def close(self) -> None:
        if self.client and self.client.is_connected:
            try:
                await self.client.stop_notify(NOTIFY_UUID)
            except Exception:  # noqa: BLE001
                pass
            await self.client.disconnect()
        if self.jsonl:
            self.jsonl.close()

    # -- request/response -------------------------------------------------
    async def request(self, code: int, body: bytes = b"", timeout: Optional[float] = None,
                      note: str = "") -> Optional[Message]:
        from bleak import BleakClient  # noqa: F401 - ensure bleak present

        assert self.client is not None
        seq = self.seq
        self.seq = (self.seq + 1) & 0xFF
        mid = self.mid
        self.mid = 1 if self.mid >= 0x3FFFFFFE else self.mid + 1
        frame = build_frame(seq, code, mid, body)
        future: asyncio.Future = asyncio.get_running_loop().create_future()
        self.pending[mid] = future
        self._record("tx", None, note or f"code {code}", {"raw": frame.hex(" "), "code": code, "mid": mid})
        started = time.monotonic()
        try:
            for offset in range(0, len(frame), 200):
                await self.client.write_gatt_char(WRITE_UUID, frame[offset:offset + 200], response=True)
        except Exception as exc:  # noqa: BLE001
            print(f"[ble] write failed for code {code}: {exc}")
            self.pending.pop(mid, None)
            return None
        try:
            msg = await asyncio.wait_for(future, timeout if timeout is not None else self.timeout)
        except asyncio.TimeoutError:
            self.pending.pop(mid, None)
            if self.verbose:
                print(f"  ! code {code} timeout after {time.monotonic() - started:.2f}s")
            return None
        finally:
            self.pending.pop(mid, None)
        if msg.code == RESPONSE_OK:
            elapsed = time.monotonic() - started
            if self.verbose:
                print(f"  > code {code} -> OK in {elapsed * 1000:.0f}ms {summarize_pb(msg.body)}")
        return msg

    # -- composite commands ----------------------------------------------
    async def get_options(self, ids: Iterable[int]) -> Optional[Message]:
        body = b"".join(pb_int(1, i) for i in ids)
        return await self.request(8, body, note=f"GET_OPTIONS {list(ids)}")

    async def get_photo(self, ids: Iterable[int], mode: int) -> Optional[Message]:
        body = b"".join(pb_int(1, i) for i in ids) + pb_int(2, mode)
        return await self.request(10, body, note=f"GET_PHOTO {list(ids)} mode={mode}")

    async def set_photo(self, opt: int, value: bytes, mode: int) -> Optional[Message]:
        # field 1: packed varint list of the option types being written
        # field 2: nested PhotographyOptions keyed by the same type number
        # field 3: FunctionMode
        body = pb_bytes(1, _varint_bytes(opt)) + pb_bytes(2, value) + pb_int(3, mode)
        return await self.request(9, body, note=f"SET_PHOTO {opt} mode={mode}")

    async def set_option(self, opt: int, value: int) -> Optional[Message]:
        body = pb_int(1, opt) + pb_bytes(2, pb_int(opt, value))
        return await self.request(7, body, note=f"SET_OPTION {opt}={value}")


def _varint_bytes(value: int) -> bytes:
    out = bytearray()
    put_varint(out, value)
    return bytes(out)


def option_reply_ids(body: bytes) -> list[int]:
    """GetOptions reply: field 1 carries the option ids the camera returned."""
    ids: list[int] = []
    try:
        fields = pb_fields(body)
    except ValueError:
        return ids
    for field in fields:
        if field.number != 1:
            continue
        if field.wire == 0:
            ids.append(int(field.value))
        elif field.wire == 2:
            data = field.value
            offset = 0
            try:
                while offset < len(data):
                    value, offset = read_varint(data, offset)
                    ids.append(value)
            except ValueError:
                pass
    return ids


def option_reply_values(body: bytes) -> list[PbField]:
    """GetOptions reply: field 2 is an Options message keyed by option type."""
    try:
        fields = pb_fields(body)
    except ValueError:
        return []
    for field in fields:
        if field.number == 2 and field.wire == 2:
            try:
                return pb_fields(field.value)
            except ValueError:
                return []
    return []


def photo_reply_types(body: bytes) -> list[int]:
    """Best-effort list of photography option types present in a code-10 reply.

    The reply layout is not fully pinned down: field 1 may carry the returned
    type ids (like GET_OPTIONS), or the values may sit directly under field 2.
    Look at both so a sweep does not report a false negative.
    """
    try:
        fields = pb_fields(body)
    except ValueError:
        return []
    ids = option_reply_ids(body)
    if ids:
        return ids
    values = option_reply_values(body)
    if values:
        return [field.number for field in values]
    if any(field.number in (1, 2) for field in fields):
        return []  # recognized envelope but empty -> nothing supported
    return [field.number for field in fields]


# ---------------------------------------------------------------------------
# Live CLI commands
# ---------------------------------------------------------------------------


async def cmd_gatt(args: argparse.Namespace) -> int:
    cam = Camera(args.name, args.address, args.timeout, args.log_dir, args.verbose)
    if not await cam.connect():
        return 1
    try:
        assert cam.client is not None
        services = cam.client.services
        for service in services:
            print(f"\nservice {service.uuid}")
            for char in service.characteristics:
                props = ",".join(char.properties)
                print(f"  char {char.uuid}  [{props}]")
                if args.read and "read" in char.properties:
                    try:
                        value = await cam.client.read_gatt_char(char.uuid)
                        print(f"       read -> {bytes(value).hex(' ')}")
                    except Exception as exc:  # noqa: BLE001
                        print(f"       read failed: {exc}")
    finally:
        await cam.close()
    return 0


async def cmd_info(args: argparse.Namespace) -> int:
    cam = Camera(args.name, args.address, args.timeout, args.log_dir, args.verbose)
    if not await cam.connect():
        return 1
    try:
        print("\n## device identity / telemetry (GET_OPTIONS 48,30,15,11,20,176,97,14,128)")
        reply = await cam.get_options([48, 30, 15, 11, 20, 176, 97, 14, 128])
        if reply:
            print(dump_pb(reply.body))
        print("\n## capture status (code 15)")
        reply = await cam.request(15)
        if reply:
            print(f"  code={reply.code} {summarize_pb(reply.body)}")
        print("\n## firmware versions (code 242)")
        reply = await cam.request(242)
        if reply:
            print(f"  code={reply.code} {summarize_pb(reply.body)}")
    finally:
        await cam.close()
    return 0


async def cmd_sweep_options(args: argparse.Namespace) -> int:
    cam = Camera(args.name, args.address, args.timeout, args.log_dir, args.verbose)
    if not await cam.connect():
        return 1
    supported: dict[int, str] = {}
    try:
        ids = list(range(args.start, args.end + 1))
        for start in range(0, len(ids), args.batch):
            batch = ids[start:start + args.batch]
            reply = await cam.get_options(batch)
            await asyncio.sleep(args.delay / 1000.0)
            if not reply:
                print(f"  batch {batch[0]}..{batch[-1]}: no reply")
                continue
            returned = option_reply_ids(reply.body)
            values = option_reply_values(reply.body)
            if not returned:
                # Some replies omit the id list; the option message keys are then
                # the only evidence of which ids the camera answered.
                returned = [field.number for field in values]
            for option_id in returned:
                supported[option_id] = OPTION_NAMES.get(option_id, "?")
            print(f"  batch {batch[0]:>3}..{batch[-1]:<3} -> ids={returned} "
                  f"{'(empty body)' if not reply.body else ''}")
            if args.verbose and reply.body:
                print("    " + dump_pb(reply.body).replace("\n", "\n    "))
            if not args.verbose:
                for field in values:
                    print(f"    f{field.number} ({OPTION_NAMES.get(field.number, '?')}): "
                          f"{field.value if field.wire == 0 else field.value.hex(' ') if isinstance(field.value, bytes) else field.value}")
        print("\n## supported device options")
        for option_id in sorted(supported):
            print(f"  {option_id:>3}  {supported[option_id]}")
        print(f"total: {len(supported)}")
        missing = [i for i in ids if i not in supported]
        print(f"rejected/filtered ids: {missing}")
    finally:
        await cam.close()
    return 0


async def cmd_sweep_photo(args: argparse.Namespace) -> int:
    cam = Camera(args.name, args.address, args.timeout, args.log_dir, args.verbose)
    if not await cam.connect():
        return 1
    try:
        modes = [int(m) for m in args.modes.split(",") if m.strip()]
        for mode in modes:
            print(f"\n## function_mode {mode} ({FUNCTION_MODES.get(mode, '?')})")
            ids = list(range(args.start, args.end + 1))
            for start in range(0, len(ids), args.batch):
                batch = ids[start:start + args.batch]
                reply = await cam.get_photo(batch, mode)
                await asyncio.sleep(args.delay / 1000.0)
                if not reply:
                    print(f"  batch {batch[0]:>3}..{batch[-1]:<3}: no reply")
                    continue
                if not reply.body:
                    print(f"  batch {batch[0]:>3}..{batch[-1]:<3}: empty body (none accepted)")
                    continue
                returned = photo_reply_types(reply.body)
                print(f"  batch {batch[0]:>3}..{batch[-1]:<3} types={returned}")
                print("    " + dump_pb(reply.body).replace("\n", "\n    "))
    finally:
        await cam.close()
    return 0


async def cmd_sweep_codes(args: argparse.Namespace) -> int:
    cam = Camera(args.name, args.address, args.timeout, args.log_dir, args.verbose)
    if not await cam.connect():
        return 1
    include = set(args.include) if args.include else set()
    try:
        print(f"# empty-body sweep codes {args.start}..{args.end}"
              f" (skipping {len(DANGEROUS_CODES)} state-changing codes)")
        print(f"{'code':>5}  {'name':<38} {'reply':>5} {'ms':>6}  body / notes")
        for code in range(args.start, args.end + 1):
            if code in DANGEROUS_CODES and code not in include:
                continue
            before = len(cam.notifications)
            started = time.monotonic()
            reply = await cam.request(code, timeout=args.timeout)
            elapsed = (time.monotonic() - started) * 1000
            await asyncio.sleep(args.delay / 1000.0)
            name = COMMAND_CANDIDATES.get(code, KNOWN_CODES.get(code, "?"))
            events = cam.notifications[before:]
            note = ""
            if events:
                note = "events: " + ", ".join(f"{e['code']}({e['name']})" for e in events[:4])
            if reply is None:
                print(f"{code:>5}  {name:<38} {'--':>5} {elapsed:>6.0f}  timeout {note}")
                continue
            body = reply.body.hex(" ")
            summary = summarize_pb(reply.body)
            flag = "  <== keep" if reply.code == RESPONSE_OK and reply.body else ""
            print(f"{code:>5}  {name:<38} {reply.code:>5} {elapsed:>6.0f}  {summary or '(empty)'} {note}{flag}")
    finally:
        await cam.close()
    return 0


async def cmd_listen(args: argparse.Namespace) -> int:
    cam = Camera(args.name, args.address, args.timeout, args.log_dir, args.verbose)
    if not await cam.connect():
        return 1
    print(f"# listening {args.seconds}s -- interact with the camera now to harvest events")
    try:
        await asyncio.sleep(args.seconds)
    finally:
        print("\n## events seen")
        seen: dict[int, int] = {}
        for event in cam.notifications:
            seen[event["code"]] = seen.get(event["code"], 0) + 1
        for code, count in sorted(seen.items()):
            print(f"  {code:>5} x{count:<3} {NOTIFICATION_NAMES.get(code, '?')}")
        await cam.close()
    return 0


async def cmd_recon(args: argparse.Namespace) -> int:
    """One-shot reconnaissance: identity, option support map, photo map, events."""
    cam = Camera(args.name, args.address, args.timeout, args.log_dir, args.verbose)
    if not await cam.connect():
        return 1
    try:
        print("\n=== 1. identity ===")
        reply = await cam.get_options([48, 30, 15, 11, 20, 176, 97, 128])
        if reply:
            print(dump_pb(reply.body))

        print("\n=== 2. device option support map ===")
        supported: dict[int, str] = {}
        for start in range(0, 196, 12):
            batch = list(range(start, min(start + 12, 196)))
            reply = await cam.get_options(batch)
            await asyncio.sleep(args.delay / 1000.0)
            if not reply:
                print(f"  {batch[0]}..{batch[-1]}: timeout")
                continue
            returned = option_reply_ids(reply.body)
            if not returned:
                returned = [field.number for field in option_reply_values(reply.body)]
            for option_id in returned:
                supported[option_id] = OPTION_NAMES.get(option_id, "?")
            rejected = [i for i in batch if i not in returned]
            print(f"  {batch[0]:>3}..{batch[-1]:<3} ok={returned} rejected={rejected}")
        print("\n  supported options:")
        for option_id in sorted(supported):
            print(f"    {option_id:>3}  {supported[option_id]}")

        print("\n=== 3. photography option map (modes 6,7) ===")
        for mode in (6, 7):
            print(f"\n  -- mode {mode} ({FUNCTION_MODES.get(mode, '?')})")
            types: list[int] = []
            for start in range(0, 113, 24):
                batch = list(range(start, min(start + 24, 113)))
                reply = await cam.get_photo(batch, mode)
                await asyncio.sleep(args.delay / 1000.0)
                if reply and reply.body:
                    types.extend(photo_reply_types(reply.body))
                    print(f"    {batch[0]:>3}..{batch[-1]:<3} -> {photo_reply_types(reply.body)}")
                    if args.verbose:
                        print("      " + dump_pb(reply.body).replace("\n", "\n      "))
                else:
                    print(f"    {batch[0]:>3}..{batch[-1]:<3} -> no reply")
            named = ", ".join(f"{t}({PHOTO_OPTION_NAMES.get(t, '?')})" for t in sorted(set(types)))
            print(f"    supported: {named or '(none)'}")

        print(f"\n=== 4. passive events for {args.events}s ===")
        await asyncio.sleep(args.events)
        seen: dict[int, int] = {}
        for event in cam.notifications:
            seen[event["code"]] = seen.get(event["code"], 0) + 1
        for code, count in sorted(seen.items()):
            print(f"  {code:>5} x{count:<3} {NOTIFICATION_NAMES.get(code, '?')}")
        print("\n(re-run with --verbose to see every protobuf body)")
    finally:
        await cam.close()
    return 0


async def cmd_raw(args: argparse.Namespace) -> int:
    cam = Camera(args.name, args.address, args.timeout, args.log_dir, args.verbose)
    if not await cam.connect():
        return 1
    try:
        frame = bytes.fromhex(args.hex.replace(" ", ""))
        await cam.client.write_gatt_char(WRITE_UUID, frame, response=True)  # type: ignore[union-attr]
        print(f"sent {len(frame)}B; waiting {args.wait}s for replies")
        await asyncio.sleep(args.wait)
    finally:
        await cam.close()
    return 0


async def cmd_set_option(args: argparse.Namespace) -> int:
    cam = Camera(args.name, args.address, args.timeout, args.log_dir, args.verbose)
    if not await cam.connect():
        return 1
    try:
        reply = await cam.set_option(args.opt, args.value)
        print(f"SET_OPTIONS {args.opt}={args.value}: "
              f"{'no reply' if reply is None else f'code={reply.code} {summarize_pb(reply.body)}'}")
        await asyncio.sleep(0.4)
    finally:
        await cam.close()
    return 0


async def cmd_set_photo(args: argparse.Namespace) -> int:
    if args.kind == "int":
        value = pb_int(args.opt, int(args.value))
    elif args.kind == "sint":
        value = pb_sint32(args.opt, int(args.value))
    elif args.kind == "double":
        value = pb_double(args.opt, args.value)
    else:
        value = pb_bytes(args.opt, bytes.fromhex(args.hex.replace(" ", "")))
    cam = Camera(args.name, args.address, args.timeout, args.log_dir, args.verbose)
    if not await cam.connect():
        return 1
    try:
        print(f"body value = {value.hex(' ')}")
        reply = await cam.set_photo(args.opt, value, args.mode)
        if reply is None:
            print("no reply")
        else:
            print(f"code={reply.code} reply={summarize_pb(reply.body)}")
            accepted = option_reply_ids(reply.body)
            print(f"accepted types (field 1): {accepted}"
                  f"{'  <== camera accepted' if args.opt in accepted else '  <== rejected or empty echo'}")
        await asyncio.sleep(0.4)
    finally:
        await cam.close()
    return 0


# ---------------------------------------------------------------------------
# Self-test
# ---------------------------------------------------------------------------

VECTORS = [
    # (full frame hex from the manual, description)
    ("55 43 44 32 01 0C 05 36 09 00 00 00 79 50 02 FD D5 88 D9 00 00 48 5B A5 48", "heartbeat"),
    ("55 43 44 32 01 0C 04 38 10 00 00 00 07 00 02 38 00 00 80 00 00 08 28 12 03 C0 02 00 F2 37 F5 49", "switch photo"),
    ("55 43 44 32 01 0C 04 01 0D 00 00 00 08 00 02 01 00 00 80 00 00 08 28 08 29 DA 0D 88 78", "get mode"),
    ("55 43 44 32 01 0C 04 02 09 00 00 00 03 00 02 02 00 00 80 00 00 8D D1 BE 84", "photo"),
    ("55 43 44 32 01 0C 04 04 09 00 00 00 04 00 02 04 00 00 80 00 00 25 64 6A 12", "record start"),
    ("55 43 44 32 01 0C 04 09 09 00 00 00 05 00 02 09 00 00 80 00 00 0D 55 44 8A", "record stop"),
    ("55 43 44 32 01 0C 04 35 10 00 00 00 07 00 02 35 00 00 80 00 00 08 61 12 03 88 06 01 32 90 22 76", "bt wakeup"),
    ("55 43 44 32 01 0C 04 07 09 00 00 00 DB 00 02 07 00 00 80 00 00 1F 1E EC D6", "shutdown"),
]


def cmd_selftest(_args: argparse.Namespace) -> int:
    failures = 0
    for hex_text, label in VECTORS:
        frame = bytes.fromhex(hex_text)
        stored = int.from_bytes(frame[-4:], "little")
        computed = checksum(frame[:-4])
        parsed = list(parse_frames(frame))
        ok = stored == computed and len(parsed) == 1
        print(f"{'PASS' if ok else 'FAIL'}  checksum/parse  {label:<14} stored=0x{stored:08X} computed=0x{computed:08X}")
        failures += 0 if ok else 1

    # Round-trip every "minimal usable hex" frame from the manual.
    cases = [
        ((0x38, 7, 0x38, "08 28 12 03 C0 02 00"), "switch photo"),
        ((0x01, 8, 0x01, "08 28 08 29"), "get mode"),
        ((0x02, 3, 0x02, ""), "photo"),
        ((0x04, 4, 0x04, ""), "record start"),
        ((0x09, 5, 0x09, ""), "record stop"),
        ((0x35, 7, 0x35, "08 61 12 03 88 06 01"), "bt wakeup"),
        ((0x07, 219, 0x07, ""), "shutdown"),
    ]
    expected_by_label = {label: bytes.fromhex(hex_text) for hex_text, label in VECTORS}
    for (seq, code, mid, body_hex), label in cases:
        built = build_frame(seq, code, mid, bytes.fromhex(body_hex))
        expected = expected_by_label[label]
        ok = built == expected
        print(f"{'PASS' if ok else 'FAIL'}  build          code={code:<3} "
              f"{'bytes match' if ok else built.hex(' ') + ' != ' + expected.hex(' ')}")
        failures += 0 if ok else 1

    # Protobuf round-trips: option 41 -> 08 29, BT_WAKEUP 97 -> 88 06, assistive grid 128 -> 80 08
    pb_cases = [
        (pb_int(1, 41), "0829"),
        (pb_int(97, 1), "880601"),
        (pb_int(128, 1), "800801"),
        (pb_sint32(7, -2), "3803"),
        (pb_bytes(2, bytes.fromhex("c80200")), "1203c80200"),
    ]
    for built, expected_hex in pb_cases:
        ok = built.hex() == expected_hex
        print(f"{'PASS' if ok else 'FAIL'}  protobuf       {built.hex()} == {expected_hex}")
        failures += 0 if ok else 1

    print(f"\n{'all checks passed' if not failures else f'{failures} failure(s)'}")
    return 1 if failures else 0


# ---------------------------------------------------------------------------
# CLI
# ---------------------------------------------------------------------------


def main(argv: Optional[list[str]] = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)

    sub.add_parser("selftest", help="verify checksum, framing and frame builders").set_defaults(func=cmd_selftest)

    p = sub.add_parser("decode", help="re-decode an Android lab log")
    p.add_argument("path")
    p.add_argument("-v", "--verbose", action="store_true")
    p.set_defaults(func=lambda a: decode_log(a.path, a.verbose))

    p = sub.add_parser("build", help="build one UCD2 frame as hex")
    p.add_argument("--code", type=lambda x: int(x, 0), required=True)
    p.add_argument("--body", default="")
    p.add_argument("--seq", type=lambda x: int(x, 0), default=1)
    p.add_argument("--mid", type=lambda x: int(x, 0), default=1)
    p.set_defaults(func=cmd_build)

    def live_parser(name: str, help_text: str) -> argparse.ArgumentParser:
        live = sub.add_parser(name, help=help_text)
        live.add_argument("--name", help="camera advertised name fragment, prioritized over automatic discovery")
        live.add_argument("--address", default=None, help="BLE address (Windows MAC)")
        live.add_argument("--timeout", type=float, default=1.5, help="reply timeout seconds")
        live.add_argument("--delay", type=int, default=60, help="delay between requests ms")
        live.add_argument("--log-dir", default="logs")
        live.add_argument("-v", "--verbose", action="store_true")
        return live

    p = live_parser("gatt", "dump GATT table, optionally read every readable char")
    p.add_argument("--read", action="store_true")
    p.set_defaults(func=cmd_gatt)

    p = live_parser("info", "identity, battery, storage and firmware reads")
    p.set_defaults(func=cmd_info)

    p = live_parser("sweep-options", "find supported device options (code 8)")
    p.add_argument("--start", type=int, default=0)
    p.add_argument("--end", type=int, default=195)
    p.add_argument("--batch", type=int, default=12)
    p.set_defaults(func=cmd_sweep_options)

    p = live_parser("sweep-photo", "find supported photography options (code 10)")
    p.add_argument("--modes", default="6,7")
    p.add_argument("--start", type=int, default=0)
    p.add_argument("--end", type=int, default=112)
    p.add_argument("--batch", type=int, default=24)
    p.set_defaults(func=cmd_sweep_photo)

    p = live_parser("sweep-codes", "probe command codes with empty bodies")
    p.add_argument("--start", type=int, default=0)
    p.add_argument("--end", type=int, default=260)
    p.add_argument("--include", type=int, nargs="*", default=[], help="dangerous codes to include anyway")
    p.set_defaults(func=cmd_sweep_codes)

    p = live_parser("listen", "passive event harvest")
    p.add_argument("--seconds", type=int, default=60)
    p.set_defaults(func=cmd_listen)

    p = live_parser("recon", "identity + option map + photo map + events in one go")
    p.add_argument("--events", type=int, default=10)
    p.set_defaults(func=cmd_recon)

    p = live_parser("raw", "write raw hex to BE81 and print whatever arrives")
    p.add_argument("hex")
    p.add_argument("--wait", type=float, default=3.0)
    p.set_defaults(func=cmd_raw)

    p = live_parser("set-opt", "write a device option (code 7) and show the reply")
    p.add_argument("--opt", type=int, required=True)
    p.add_argument("--value", type=int, default=1)
    p.set_defaults(func=cmd_set_option)

    p = live_parser("set-photo", "write a photography option (code 9) and check the echo")
    p.add_argument("--opt", type=int, required=True)
    p.add_argument("--mode", type=int, default=7)
    p.add_argument("--kind", choices=("int", "sint", "double", "bytes"), default="int")
    p.add_argument("--value", type=float, default=1.0)
    p.add_argument("--hex", default="00")
    p.set_defaults(func=cmd_set_photo)

    args = parser.parse_args(argv)
    try:
        result = args.func(args)
        if asyncio.iscoroutine(result):
            result = asyncio.run(result)
        return int(result or 0)
    except KeyboardInterrupt:
        print("\ninterrupted")
        return 130


if __name__ == "__main__":
    sys.exit(main())
