# SPDX-License-Identifier: MIT
"""Minimal ONC RPC file service and client for the stand-in player (UDP).

Server side: portmap GETPORT, MOUNT v1 MNT/UMNT, NFS v2 NULL/GETATTR/LOOKUP/
READ/READDIR/STATFS over a small in-memory tree.  Every call is logged with
its decoded arguments, which is the point: it shows what the observed program
asks a player for.

Client side: the same three protocols, used to read what the observed program
serves on its own ports.
"""
import socket
import struct
import time

PMAP, MOUNT, NFS = 100000, 100005, 100003
NFREG, NFDIR = 1, 2
NFS_OK, NFSERR_NOENT, NFSERR_NOTDIR, NFSERR_STALE = 0, 2, 20, 70


def xdr_opaque(data):
    return struct.pack(">I", len(data)) + data + b"\0" * (-len(data) % 4)


class Reader:
    def __init__(self, data, pos=0):
        self.data, self.pos = data, pos

    def u32(self):
        (v,) = struct.unpack_from(">I", self.data, self.pos)
        self.pos += 4
        return v

    def fixed(self, n):
        v = self.data[self.pos:self.pos + n]
        self.pos += n + (-n % 4)
        return v

    def opaque(self):
        return self.fixed(self.u32())

    def rest(self):
        return self.data[self.pos:]


def name_text(raw):
    """File names on the Link are UTF-16LE; show them readably either way."""
    if len(raw) % 2 == 0 and len(raw) >= 2 and all(b == 0 for b in raw[1::2]):
        return raw.decode("utf-16-le", "replace")
    try:
        return raw.decode("utf-8")
    except UnicodeDecodeError:
        return raw.hex()


class Tree:
    """Path -> bytes (file) or None (directory).  Paths use '/' and no trailing slash."""

    def __init__(self):
        self.nodes = {"": None}
        self.ids = {"": 1}
        self.by_id = {1: ""}
        self.mtime = 1_794_000_000

    def add_file(self, path, data):
        parts = path.strip("/").split("/")
        for i in range(1, len(parts)):
            self._ensure("/".join(parts[:i]), None)
        self._ensure("/".join(parts), data)

    def _ensure(self, path, data):
        if path not in self.nodes:
            self.ids[path] = len(self.ids) + 1
            self.by_id[self.ids[path]] = path
        self.nodes[path] = data

    def handle(self, path):
        return struct.pack(">I", self.ids[path]) + b"STANDIN-HANDLE".ljust(28, b"\0")

    def path_of(self, handle):
        (ident,) = struct.unpack_from(">I", handle, 0)
        return self.by_id.get(ident)

    def fattr(self, path):
        data = self.nodes[path]
        is_dir = data is None
        size = 4096 if is_dir else len(data)
        return struct.pack(">17I", NFDIR if is_dir else NFREG, (0o040755 if is_dir else 0o100644), 1, 0, 0,
                           size, 4096, 0, (size + 511) // 512, 1, self.ids[path],
                           self.mtime, 0, self.mtime, 0, self.mtime, 0)

    def children(self, path):
        prefix = path + "/" if path else ""
        out = []
        for p in self.nodes:
            if p and p.startswith(prefix) and "/" not in p[len(prefix):]:
                out.append(p[len(prefix):])
        return sorted(out)


class FileService:
    """Answers RPC calls for one stand-in player."""

    def __init__(self, tree, note, mount_port=20048, nfs_port=2049, exports=("/C/", "/B/"), wide_names=True):
        self.tree, self.note = tree, note
        self.mount_port, self.nfs_port = mount_port, nfs_port
        self.exports = exports
        self.wide = wide_names
        self.calls = []
        self.read_bytes = 0

    def _name(self, raw):
        return name_text(raw)

    def handle(self, port, data):
        r = Reader(data)
        xid, mtype = r.u32(), r.u32()
        if mtype != 0:
            return None
        rpcvers, prog, vers, proc = r.u32(), r.u32(), r.u32(), r.u32()
        cred_flavor, cred = r.u32(), r.opaque()
        verf_flavor, verf = r.u32(), r.opaque()
        head = struct.pack(">IIIIII", xid, 1, 0, 0, 0, 0)
        body = self._dispatch(prog, vers, proc, r, cred_flavor, cred)
        if body is None:
            self.note(f"RPC prog={prog} vers={vers} proc={proc} UNHANDLED args={r.rest().hex()}")
            return struct.pack(">IIIIII", xid, 1, 0, 0, 0, 3)  # PROC_UNAVAIL
        return head + body

    def _dispatch(self, prog, vers, proc, r, cred_flavor, cred):
        log = self.note
        if prog == PMAP and proc == 3:
            want_prog, want_vers, proto, _port = r.u32(), r.u32(), r.u32(), r.u32()
            port = {MOUNT: self.mount_port, NFS: self.nfs_port}.get(want_prog, 0)
            log(f"PMAP GETPORT prog={want_prog} vers={want_vers} proto={proto} -> {port} "
                f"(cred flavor {cred_flavor} len {len(cred)})")
            self.calls.append(("getport", want_prog, want_vers, proto))
            return struct.pack(">I", port)
        if prog == PMAP and proc == 0:
            return b""
        if prog == MOUNT:
            if proc == 0:
                return b""
            if proc == 1:
                raw = r.opaque()
                path = self._name(raw)
                ok = path in self.exports
                log(f"MOUNT v{vers} MNT raw={raw.hex()} path={path!r} -> {'ok' if ok else 'ENOENT'}")
                self.calls.append(("mnt", path))
                if not ok:
                    return struct.pack(">I", NFSERR_NOENT)
                return struct.pack(">I", 0) + self.tree.handle("")
            if proc == 3:
                raw = r.opaque()
                log(f"MOUNT UMNT path={self._name(raw)!r}")
                return b""
            if proc == 5:
                log("MOUNT EXPORT")
                return struct.pack(">I", 0)
        if prog == NFS and vers == 2:
            if proc == 0:
                return b""
            if proc == 1:
                path = self.tree.path_of(r.fixed(32))
                log(f"NFS GETATTR {path!r}")
                self.calls.append(("getattr", path))
                if path is None:
                    return struct.pack(">I", NFSERR_STALE)
                return struct.pack(">I", NFS_OK) + self.tree.fattr(path)
            if proc == 4:
                parent = self.tree.path_of(r.fixed(32))
                raw = r.opaque()
                name = self._name(raw)
                self.calls.append(("lookup", parent, name))
                if parent is None:
                    log(f"NFS LOOKUP stale handle name={name!r}")
                    return struct.pack(">I", NFSERR_STALE)
                path = (parent + "/" + name) if parent else name
                found = path in self.tree.nodes
                log(f"NFS LOOKUP dir={parent!r} raw={raw.hex()} name={name!r} -> {'ok' if found else 'ENOENT'}")
                if not found:
                    return struct.pack(">I", NFSERR_NOENT)
                return struct.pack(">I", NFS_OK) + self.tree.handle(path) + self.tree.fattr(path)
            if proc == 6:
                path = self.tree.path_of(r.fixed(32))
                offset, count, total = r.u32(), r.u32(), r.u32()
                self.calls.append(("read", path, offset, count))
                data = self.tree.nodes.get(path) if path is not None else None
                if data is None:
                    log(f"NFS READ {path!r} bad handle")
                    return struct.pack(">I", NFSERR_STALE)
                chunk = data[offset:offset + count]
                self.read_bytes += len(chunk)
                log(f"NFS READ {path!r} off={offset} count={count} total={total} -> {len(chunk)}")
                return struct.pack(">I", NFS_OK) + self.tree.fattr(path) + xdr_opaque(chunk)
            if proc == 16:
                path = self.tree.path_of(r.fixed(32))
                cookie, count = r.u32(), r.u32()
                names = self.tree.children(path) if path is not None else []
                log(f"NFS READDIR {path!r} cookie={cookie} count={count} -> {names}")
                self.calls.append(("readdir", path))
                out = struct.pack(">I", NFS_OK)
                for i, name in enumerate(names[cookie:], start=cookie + 1):
                    full = (path + "/" + name) if path else name
                    raw = name.encode("utf-16-le") if self.wide else name.encode()
                    out += struct.pack(">II", 1, self.tree.ids[full]) + xdr_opaque(raw) + struct.pack(">I", i)
                return out + struct.pack(">II", 0, 1)
            if proc == 17:
                r.fixed(32)
                log("NFS STATFS")
                return struct.pack(">IIIIII", NFS_OK, 8192, 4096, 1 << 20, 1 << 19, 1 << 19)
        return None


class RpcClient:
    """Blocking UDP RPC client bound to a loopback address."""

    def __init__(self, local_ip, server_ip, note, timeout=2.0):
        self.server_ip, self.note = server_ip, note
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind((local_ip, 0))
        self.sock.settimeout(timeout)
        self.xid = int(time.time() * 1000) & 0x7FFFFFFF

    def close(self):
        self.sock.close()

    def call(self, port, prog, vers, proc, args=b"", tries=3):
        self.xid += 1
        msg = struct.pack(">IIIIII", self.xid, 0, 2, prog, vers, proc) + struct.pack(">IIII", 0, 0, 0, 0) + args
        for _ in range(tries):
            self.sock.sendto(msg, (self.server_ip, port))
            try:
                while True:
                    data, _src = self.sock.recvfrom(70000)
                    r = Reader(data)
                    if r.u32() != self.xid:
                        continue
                    mtype, stat = r.u32(), r.u32()
                    if mtype != 1 or stat != 0:
                        raise RuntimeError(f"rpc denied {data[:32].hex()}")
                    r.u32()
                    r.opaque()
                    accept = r.u32()
                    if accept != 0:
                        raise RuntimeError(f"rpc accept_stat {accept}")
                    return r
            except socket.timeout:
                continue
        raise TimeoutError(f"no answer from {self.server_ip}:{port} prog {prog} proc {proc}")

    def getport(self, prog, vers, proto=17):
        return self.call(111, PMAP, 2, 3, struct.pack(">IIII", prog, vers, proto, 0)).u32()

    def mnt(self, port, path_raw, vers=1):
        r = self.call(port, MOUNT, vers, 1, xdr_opaque(path_raw))
        status = r.u32()
        return status, (r.fixed(32) if status == 0 else None)

    def export_list(self, port, vers=1):
        return self.call(port, MOUNT, vers, 5).rest()

    def getattr(self, port, fh):
        r = self.call(port, NFS, 2, 1, fh)
        status = r.u32()
        return status, (struct.unpack(">17I", r.fixed(68)) if status == 0 else None)

    def lookup(self, port, fh, name_raw):
        r = self.call(port, NFS, 2, 4, fh + xdr_opaque(name_raw))
        status = r.u32()
        if status != 0:
            return status, None, None
        return 0, r.fixed(32), struct.unpack(">17I", r.fixed(68))

    def read(self, port, fh, offset, count):
        r = self.call(port, NFS, 2, 6, fh + struct.pack(">III", offset, count, 0))
        status = r.u32()
        if status != 0:
            return status, None, b""
        attr = struct.unpack(">17I", r.fixed(68))
        return 0, attr, r.opaque()

    def readdir(self, port, fh, cookie=0, count=4096):
        r = self.call(port, NFS, 2, 16, fh + struct.pack(">II", cookie, count))
        status = r.u32()
        entries = []
        if status != 0:
            return status, entries
        while r.u32() == 1:
            fileid = r.u32()
            name = r.opaque()
            cookie = r.u32()
            entries.append((fileid, name, cookie))
        return 0, entries
