# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""The other end of the console's network cable, for the tests: xemu's udp backend sends each Ethernet frame as one datagram here. It
answers ARP, DHCP, ICMP echo, DNS (every name is this peer) and SNTP, and records what it saw, so no test needs a real network or the
internet. From the protocols' RFCs (826, 2131, 792, 1035, 4330)."""
import socket, struct, threading, time

MAC, ADDRESS, GUEST, MASK = bytes.fromhex("02004f4d4f53"), bytes([10, 9, 8, 1]), bytes([10, 9, 8, 50]), bytes([255, 255, 255, 0])
NTP_1970 = 2208988800


def checksum(data):
    data += b"\0" * (len(data) & 1)
    total = sum(struct.unpack(f">{len(data) // 2}H", data))
    while total >> 16:
        total = (total & 0xFFFF) + (total >> 16)
    return ~total & 0xFFFF


class Peer(threading.Thread):
    """unix_time: what the time server says. dhcp: answer DHCP. bad_first: before the good time answer, send three that must not be taken."""

    def __init__(self, unix_time, dhcp=True, bad_first=False):
        super().__init__(daemon=True)
        self.unix_time, self.dhcp, self.bad_first = unix_time, dhcp, bad_first
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind(("127.0.0.1", 0))
        self.sock.settimeout(0.2)
        self.port, self.events, self.names, self.running = self.sock.getsockname()[1], [], [], True

    def stop(self):
        self.running = False
        self.join(2)
        self.sock.close()

    def run(self):
        while self.running:
            try:
                frame, self.to = self.sock.recvfrom(4096)
            except (socket.timeout, OSError):
                continue
            kind = frame[12:14]
            if kind == b"\x08\x06" and frame[20:22] == b"\0\x01" and frame[38:42] == ADDRESS:
                self.send(frame[6:12], b"\x08\x06", b"\0\x01\x08\0\x06\x04\0\x02" + MAC + ADDRESS + frame[22:32])
            elif kind == b"\x08\0":
                self.ip(frame[6:12], frame[14:])

    def send(self, mac, kind, payload):
        self.sock.sendto((mac + MAC + kind + payload).ljust(60, b"\0"), self.to)

    def send_ip(self, mac, to, protocol, payload):
        head = struct.pack(">BBHHHBBH", 0x45, 0, 20 + len(payload), 0, 0, 64, protocol, 0) + ADDRESS + to
        head = head[:10] + struct.pack(">H", checksum(head)) + head[12:]
        self.send(mac, b"\x08\0", head + payload)

    def send_udp(self, mac, to, source, port, data):
        self.send_ip(mac, to, 17, struct.pack(">HHHH", source, port, 8 + len(data), 0) + data)

    def ip(self, mac, packet):
        body, source = packet[(packet[0] & 15) * 4:struct.unpack(">H", packet[2:4])[0]], packet[12:16]
        if packet[9] == 1 and body[0] == 8:
            reply = b"\0\0\0\0" + body[4:]
            self.send_ip(mac, source, 1, reply[:2] + struct.pack(">H", checksum(reply)) + reply[4:])
        if packet[9] != 17:
            return
        port_from, port_to = struct.unpack(">HH", body[:4])
        data = body[8:]
        if port_to == 67:
            self.dhcp_message(mac, data)
        elif port_to == 53:
            self.names.append(self.name(data))
            end = data.index(b"\0", 12) + 5
            answer = data[:2] + b"\x81\x80\0\x01\0\x01\0\0\0\0" + data[12:end] + b"\xc0\x0c\0\x01\0\x01\0\0\0\x3c\0\x04" + ADDRESS
            self.send_udp(mac, source, 53, port_from, answer)
        elif port_to == 123:
            self.events.append("time")
            good = self.time_answer(data, self.unix_time)
            if self.bad_first:  # another request's, a clock that is not set, and a date from the past
                self.send_udp(mac, source, 123, port_from, good[:24] + b"\xAA" * 8 + good[32:])
                self.send_udp(mac, source, 123, port_from, b"\xE4" + good[1:])
                self.send_udp(mac, source, 123, port_from, self.time_answer(data, 1000000000))
                time.sleep(0.3)
            self.send_udp(mac, source, 123, port_from, good)

    @staticmethod
    def name(data):
        labels, at = [], 12
        while data[at]:
            labels.append(data[at + 1:at + 1 + data[at]].decode("ascii", "replace"))
            at += data[at] + 1
        return ".".join(labels)

    @staticmethod
    def time_answer(request, unix_time):
        stamp = struct.pack(">II", (unix_time + NTP_1970) & 0xFFFFFFFF, 0)
        return b"\x24\x02\x06\xEC" + bytes(12) + stamp + request[40:48] + stamp + stamp

    def dhcp_message(self, mac, data):
        options, at = {}, 240
        while at < len(data) and data[at] != 255:
            if data[at] == 0:
                at += 1
                continue
            options[data[at]] = data[at + 2:at + 2 + data[at + 1]]
            at += 2 + data[at + 1]
        kind = options[53][0]
        self.events.append({1: "discover", 3: "request", 7: "release"}.get(kind, f"dhcp {kind}"))
        if not self.dhcp or kind not in (1, 3):
            return
        reply = b"\x02\x01\x06\0" + data[4:8] + bytes(8) + GUEST + ADDRESS + bytes(4) + data[28:44] + bytes(192) + data[236:240]
        reply += bytes([53, 1, 2 if kind == 1 else 5, 54, 4]) + ADDRESS + bytes([1, 4]) + MASK + bytes([3, 4]) + ADDRESS + bytes([6, 4]) + ADDRESS
        reply += b"\x33\x04\0\0\x0e\x10\xff"
        self.send_udp(mac, b"\xff" * 4, 67, 68, reply)
