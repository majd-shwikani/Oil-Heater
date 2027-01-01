"""Resolve the LAN OTA hostname (e.g. oil-heater.local) to an IPv4 address.

espota.py uses Python's socket.getaddrinfo(), which on Windows does not reliably
resolve mDNS (.local) names. This PlatformIO extra script resolves the configured
upload_port before the upload starts and passes the IPv4 address to espota.

Resolution order:
  1. Direct mDNS query over UDP multicast (works even when the OS resolver /
     Python getaddrinfo does not know .local names).
  2. System resolver (socket.getaddrinfo).
  3. On Windows: PowerShell Resolve-DnsName, then ping.
If everything fails the original value is kept so the uploader reports the
usual error.
"""

import platform
import re
import socket
import struct
import subprocess
import time

Import("env")


def is_ipv4(value):
    try:
        socket.inet_aton(value)
        return value.count(".") == 3
    except OSError:
        return False


def _skip_name(data, off):
    # Skip a possibly compressed DNS name; returns new offset or None.
    for _ in range(128):
        if off >= len(data):
            return None
        length = data[off]
        if length == 0:
            return off + 1
        if (length & 0xC0) == 0xC0:
            return off + 2 if off + 2 <= len(data) else None
        off += 1 + length
    return None


def query_mdns(host, timeout=1.0):
    """Send an A? query for host to 224.0.0.251:5353 and parse the first IPv4 answer."""
    try:
        name = host.rstrip(".")
        if not name or len(name) > 253:
            return None
        q = bytearray()
        q += struct.pack("!HHHHHH", 0, 0, 1, 0, 0, 0)
        for part in name.split("."):
            raw = part.encode("ascii")
            if not raw or len(raw) > 63:
                return None
            q.append(len(raw))
            q += raw
        q.append(0)
        q += struct.pack("!HH", 1, 1)  # type A, class IN

        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            s.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_TTL, 2)
            s.settimeout(0.4)
            # Retransmit a couple of times within the timeout window.
            attempts = max(1, int(timeout / 0.4))
            for _ in range(attempts):
                s.sendto(bytes(q), ("224.0.0.251", 5353))
                deadline = time.time() + 0.4
                while time.time() < deadline:
                    try:
                        data, _addr = s.recvfrom(1500)
                    except socket.timeout:
                        break
                    except OSError:
                        break
                    if len(data) < 12:
                        continue
                    ancount = struct.unpack("!H", data[6:8])[0]
                    if ancount == 0:
                        continue
                    off = 12
                    qdcount = struct.unpack("!H", data[4:6])[0]
                    for _ in range(qdcount):
                        off = _skip_name(data, off)
                        if off is None or off + 4 > len(data):
                            off = None
                            break
                        off += 4
                    if off is None:
                        continue
                    for _ in range(ancount):
                        off = _skip_name(data, off)
                        if off is None or off + 10 > len(data):
                            break
                        rtype, _rclass, _ttl, rdlen = struct.unpack(
                            "!HHIH", data[off : off + 10]
                        )
                        off += 10
                        if off + rdlen > len(data):
                            break
                        if rtype == 1 and rdlen == 4:
                            ip = socket.inet_ntoa(data[off : off + 4])
                            if is_ipv4(ip) and not ip.startswith("0."):
                                return ip
                        off += rdlen
        finally:
            s.close()
    except Exception:
        pass
    return None


def resolve_with_socket(host):
    for family, socktype in ((socket.AF_INET, socket.SOCK_DGRAM), (socket.AF_INET, socket.SOCK_STREAM)):
        try:
            infos = socket.getaddrinfo(host, None, family, socktype)
            for info in infos:
                ip = info[4][0]
                if is_ipv4(ip):
                    return ip
        except OSError:
            pass
    return None


def resolve_with_powershell(host):
    try:
        out = subprocess.check_output(
            [
                "powershell",
                "-NoProfile",
                "-Command",
                "(Resolve-DnsName -Name '%s' -Type A -ErrorAction Stop | "
                "Where-Object { $_.IPAddress } | Select-Object -First 1).IPAddress" % host,
            ],
            stderr=subprocess.DEVNULL,
            timeout=8,
        )
        ip = out.decode(errors="ignore").strip().splitlines()[0].strip() if out else ""
        if is_ipv4(ip):
            return ip
    except Exception:
        pass
    return None


def resolve_with_ping(host):
    try:
        out = subprocess.check_output(
            ["ping", "-4", "-n", "1", "-w", "1000", host],
            stderr=subprocess.DEVNULL,
            timeout=8,
        ).decode(errors="ignore")
        for token in re.findall(r"\d+\.\d+\.\d+\.\d+", out):
            if is_ipv4(token) and not token.startswith("255."):
                return token
    except Exception:
        pass
    return None


def resolve_host(host):
    if not host or is_ipv4(host) or host.lower() in ("localhost",):
        return host

    # Retry mDNS a few times: right after a reboot the responder may be
    # briefly unavailable.
    for _ in range(5):
        ip = query_mdns(host, timeout=0.8)
        if ip:
            return ip
        time.sleep(0.3)

    ip = resolve_with_socket(host)
    if ip:
        return ip
    if platform.system() == "Windows":
        ip = resolve_with_powershell(host)
        if ip:
            return ip
    ip = resolve_with_ping(host)
    if ip:
        return ip
    return host


current = env.subst("$UPLOAD_PORT") or env.GetProjectOption("upload_port", "")
resolved = resolve_host(current)
if resolved and resolved != current:
    print("Resolved LAN OTA host %s -> %s" % (current, resolved))
    env.Replace(UPLOAD_PORT=resolved)
elif current and not is_ipv4(current):
    print("Warning: could not resolve LAN OTA host %s; upload may fail" % current)
