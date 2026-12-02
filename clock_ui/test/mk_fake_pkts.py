#!/usr/bin/env python3
"""Build the synthetic DHCP packet queue for the fake_net LD_PRELOAD test.
Writes /tmp/fake_pkts.bin: [uint32 LE len][bytes] per packet.
Packets (the board case, 2026-12-01 01:02):
  1. DISCOVER, broadcast flag 0x8000, MAC 42:21:f5:45:0e:d6 (the phone)
  2. REQUEST for 192.168.10.20, server 192.168.10.1, same MAC, bcast flag
  3. DISCOVER, NO broadcast flag, different MAC (proves unicast even
     when the client did not ask for broadcast)
"""
import struct

MAC1 = bytes.fromhex("4221f5450ed6")
MAC2 = bytes.fromhex("aabbccddeeff")
XID = 0x12345678


def pkt(msgtype, xid, mac, flags, extra=b""):
    p = struct.pack("!BBBBIHH", 1, 1, 6, 0, xid, 0, flags)
    p += bytes(16) + mac + bytes(10) + bytes(192)  # ciaddr yiaddr siaddr giaddr, chaddr, sname+file
    p += struct.pack("!I", 0x63825363)
    p += bytes([53, 1, msgtype]) + extra + bytes([255])
    if len(p) < 240:
        p += bytes(240 - len(p))
    return p


pkts = [
    pkt(1, XID, MAC1, 0x8000),
    pkt(3, XID, MAC1, 0x8000,
        bytes([50, 4]) + bytes([192, 168, 10, 20]) +
        bytes([54, 4]) + bytes([192, 168, 10, 1])),
    pkt(1, XID + 1, MAC2, 0x0000),
]
with open("/tmp/fake_pkts.bin", "wb") as f:
    for p in pkts:
        f.write(struct.pack("<I", len(p)))
        f.write(p)
print("wrote %d packets to /tmp/fake_pkts.bin" % len(pkts))
