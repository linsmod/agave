#!/usr/bin/env python3
"""Local RTSP test server for agave live-media tests.

Serves H.264 from a local clip as an RTSP-over-TCP (interleaved) live stream.
Pure Python stdlib + ffmpeg (only used once to extract Annex-B NAL units).

Usage:
  python tools/rtsp_test_server.py --fixture tools/pages/fixtures/media/clip640x360.mp4 \
         --port 8554 --fps 10 --close-after 0
"""

import argparse
import base64
import os
import random
import socket
import struct
import subprocess
import sys
import threading
import time


def log(msg):
    sys.stdout.write(msg + "\n")
    sys.stdout.flush()


def split_annexb(data):
    nals = []
    i = 0
    n = len(data)
    starts = []
    while i + 2 < n:
        if data[i] == 0 and data[i + 1] == 0:
            if data[i + 2] == 1:
                starts.append(i + 3)
                i += 3
                continue
            if i + 3 < n and data[i + 2] == 0 and data[i + 3] == 1:
                starts.append(i + 4)
                i += 4
                continue
        i += 1
    for k in range(len(starts)):
        s = starts[k]
        e = starts[k + 1] - 3 if k + 1 < len(starts) else n
        # trim trailing zero bytes before next start code
        while e > s and data[e - 1] == 0:
            e -= 1
        if e > s:
            nals.append(data[s:e])
    return nals


def load_frames(fixture):
    cmd = [
        "ffmpeg", "-v", "error", "-i", fixture,
        "-an", "-c:v", "copy", "-bsf:v", "h264_mp4toannexb",
        "-f", "h264", "-",
    ]
    data = subprocess.check_output(cmd)
    nals = split_annexb(data)
    sps = next((n for n in nals if (n[0] & 0x1F) == 7), None)
    pps = next((n for n in nals if (n[0] & 0x1F) == 8), None)
    if not sps or not pps:
        raise RuntimeError("fixture has no SPS/PPS")
    frames = []
    cur = []
    has_vcl = False
    for nal in nals:
        t = nal[0] & 0x1F
        vcl = t in (1, 5)
        if cur and ((vcl and has_vcl) or (t in (6, 7, 8, 9) and has_vcl)):
            frames.append(cur)
            cur = []
            has_vcl = False
        if t == 5:
            # Make every key frame self-contained.
            cur.append(sps)
            cur.append(pps)
        cur.append(nal)
        if vcl:
            has_vcl = True
    if cur:
        frames.append(cur)
    return sps, pps, frames




def build_rtp_packets(nal_list):
    """Returns [(rtp_payload, marker)] for one access unit."""
    packets = []
    for idx, nal in enumerate(nal_list):
        last_nal = idx == len(nal_list) - 1
        if len(nal) <= 1400:
            packets.append((nal, 1 if last_nal else 0))
        else:
            indicator = (nal[0] & 0xE0) | 28
            hdr = nal[0] & 0x1F
            payload = nal[1:]
            off = 0
            first = True
            while off < len(payload):
                chunk = payload[off:off + 1400]
                last = off + len(chunk) >= len(payload)
                fu_hdr = hdr | (0x80 if first else 0) | (0x40 if last else 0)
                packets.append((bytes([indicator, fu_hdr]) + chunk,
                                1 if (last and last_nal) else 0))
                first = False
                off += len(chunk)
    return packets


class Server:
    def __init__(self, args):
        self.port = args.port
        self.fps = args.fps
        self.close_after = args.close_after
        self.sps, self.pps, self.frames = load_frames(args.fixture)
        self.ssrc = random.randint(1, 0x7FFFFFFF)
        self.send_lock = threading.Lock()
        self.verbose = bool(args.verbose)

    def sdp(self):
        sprop = base64.b64encode(self.sps).decode() + "," + base64.b64encode(self.pps).decode()
        profile = self.sps[1:4].hex()
        return ("v=0\r\n"
                "o=- 1 1 IN IP4 127.0.0.1\r\n"
                "s=agave-test\r\n"
                "c=IN IP4 0.0.0.0\r\n"
                "t=0 0\r\n"
                "a=control:*\r\n"
                "m=video 0 RTP/AVP 96\r\n"
                "a=rtpmap:96 H264/90000\r\n"
                "a=fmtp:96 packetization-mode=1;profile-level-id=%s;sprop-parameter-sets=%s\r\n"
                "a=control:trackID=0\r\n" % (profile, sprop))

    def handle(self, conn, addr):
        conn.settimeout(None)
        buf = b""
        session = str(random.randint(10000000, 99999999))
        playing = None
        seq = random.randint(0, 0xFFFF)
        rtptime = random.randint(0, 0x7FFFFFFF)
        stop = threading.Event()
        try:
            while not stop.is_set():
                data = conn.recv(65536)
                if not data:
                    break
                buf += data
                while True:
                    hdr_end = buf.find(b"\r\n\r\n")
                    if hdr_end < 0:
                        break
                    head = buf[:hdr_end].decode("utf-8", "replace")
                    clen = 0
                    for line in head.split("\r\n")[1:]:
                        if line.lower().startswith("content-length:"):
                            clen = int(line.split(":", 1)[1].strip())
                    total = hdr_end + 4 + clen
                    if len(buf) < total:
                        break
                    buf = buf[total:]
                    lines = head.split("\r\n")
                    req = lines[0].split(" ")
                    method = req[0] if req else ""
                    cseq = "1"
                    url = req[1] if len(req) > 1 else ""
                    for line in lines[1:]:
                        if line.lower().startswith("cseq:"):
                            cseq = line.split(":", 1)[1].strip()
                    if req and (os.environ.get("RTSP_TEST_VERBOSE") or self.verbose):
                        log("req: " + lines[0])
                    resp_extra = ""
                    body = ""
                    if method == "OPTIONS":
                        resp_extra = "Public: OPTIONS, DESCRIBE, SETUP, PLAY, TEARDOWN, GET_PARAMETER\r\n"
                    elif method == "DESCRIBE":
                        body = self.sdp()
                        base = "rtsp://127.0.0.1:%d/live/" % self.port
                        resp_extra = ("Content-Base: %s\r\n"
                                      "Content-Type: application/sdp\r\n"
                                      "Content-Length: %d\r\n" % (base, len(body)))
                    elif method == "SETUP":
                        resp_extra = ("Transport: RTP/AVP/TCP;unicast;interleaved=0-1;mode=play\r\n"
                                      "Session: %s\r\n" % session)
                    elif method == "PLAY":
                        track = url if "/trackID=" in url else ("rtsp://127.0.0.1:%d/live/trackID=0" % self.port)
                        resp_extra = ("Session: %s\r\n"
                                      "Range: npt=0.000-\r\n"
                                      "RTP-Info: url=%s;seq=%d;rtptime=%d\r\n"
                                      % (session, track, seq, rtptime))
                    elif method == "TEARDOWN":
                        resp_extra = "Session: %s\r\n" % session
                        stop.set()
                    elif method == "GET_PARAMETER":
                        resp_extra = "Session: %s\r\n" % session
                    else:
                        resp_extra = "Session: %s\r\n" % session
                    resp = ("RTSP/1.0 200 OK\r\nCSeq: %s\r\n%s\r\n%s" % (cseq, resp_extra, body)).encode()
                    if os.environ.get("RTSP_TEST_VERBOSE") or self.verbose:
                        log("resp: " + repr(resp[:120]))
                    with self.send_lock:
                        conn.sendall(resp)
                    if method == "PLAY" and playing is None:
                        playing = threading.Thread(target=self.stream, args=(conn, stop), daemon=True)
                        playing.start()
        except OSError:
            pass
        finally:
            stop.set()
            try:
                conn.close()
            except OSError:
                pass

    def stream(self, conn, stop):
        frame_interval = 1.0 / float(self.fps)
        seq = random.randint(0, 0xFFFF)
        ts_base = random.randint(0, 0x7FFFFFFF)
        t0 = time.monotonic()
        idx = 0
        if self.verbose:
            log("stream start")
        try:
            while not stop.is_set():
                if idx % 10 == 0 and self.verbose:
                    log("stream idx=%d" % idx)
                if self.close_after > 0 and (time.monotonic() - t0) >= self.close_after:
                    log("closing client after %.1fs" % self.close_after)
                    try:
                        conn.shutdown(socket.SHUT_RDWR)
                    except OSError:
                        pass
                    try:
                        conn.close()
                    except OSError:
                        pass
                    stop.set()
                    return
                due = t0 + idx * frame_interval
                now = time.monotonic()
                if due > now:
                    time.sleep(min(due - now, 0.05))
                    continue
                ts = (ts_base + int(round(idx * frame_interval * 90000))) & 0xFFFFFFFF
                for payload, marker in build_rtp_packets(self.frames[idx % len(self.frames)]):
                    rtp = struct.pack(">BBHII", 0x80, (0x80 if marker else 0) | 96,
                                      seq, ts, self.ssrc) + payload
                    pkt = b"$" + bytes([0]) + struct.pack(">H", len(rtp)) + rtp
                    conn.sendall(pkt)
                    seq = (seq + 1) & 0xFFFF
                idx += 1
        except OSError:
            pass
        finally:
            stop.set()

    def serve(self):
        srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        srv.bind(("127.0.0.1", self.port))
        srv.listen(16)
        log("rtsp server listening on rtsp://127.0.0.1:%d/live (%d frames)" % (self.port, len(self.frames)))
        while True:
            conn, addr = srv.accept()
            threading.Thread(target=self.handle, args=(conn, addr), daemon=True).start()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--fixture", required=True)
    ap.add_argument("--port", type=int, default=8554)
    ap.add_argument("--fps", type=int, default=10)
    ap.add_argument("--close-after", type=float, default=0.0)
    ap.add_argument("--verbose", action="store_true")
    args = ap.parse_args()
    if not os.path.isfile(args.fixture):
        sys.stderr.write("missing fixture: %s\n" % args.fixture)
        sys.exit(2)
    Server(args).serve()


if __name__ == "__main__":
    main()