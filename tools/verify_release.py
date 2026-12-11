r"""Check an RR Turbo release exe against this source.

    python verify_release.py <downloaded RRTurbo.exe> [<your build of launcher\RRTurbo.exe>]

A release RRTurbo.exe is the launcher built from this repository (the "stub"), followed by the packed, closed files
(rtwturbo.dll and the rest) and an index. This script:
  1. finds the index at the end of the downloaded exe (before the signature, if the exe is signed),
  2. checks that the index's seal matches the index and that every packed file matches its SHA-256 in the index,
  3. hashes the stub the way the launcher itself does (launcher/integrity.inc hash_stub: the PE CheckSum and the
     Security directory entry, which code signing changes, read as zeros) and compares it with the index's "#exe" line,
  4. with your own build (launcher\build_release.bat, same MSVC toolset as the release notes name), compares the two
     stubs: equal means the launcher in the release is exactly this source.

Standard library only. Prints what it found; exit code 0 = everything checked matched.
"""
import hashlib
import struct
import sys


def pe_spots(data):
    """(CheckSum offset, Security directory entry offset, security va, security size) of a 64-bit PE, else None"""
    if len(data) < 64 or data[:2] != b"MZ":
        return None
    lf = struct.unpack_from("<I", data, 60)[0]
    if lf > (1 << 20) or lf + 24 + 152 > len(data) or data[lf:lf + 4] != b"PE\0\0":
        return None
    if struct.unpack_from("<H", data, lf + 24)[0] != 0x20B or struct.unpack_from("<I", data, lf + 24 + 108)[0] < 5:
        return None
    va, size = struct.unpack_from("<II", data, lf + 24 + 144)
    return lf + 24 + 64, lf + 24 + 144, va, size


def stub_hash(stub):
    spots = pe_spots(stub)
    if spots and spots[0] + 4 <= len(stub) and spots[1] + 8 <= len(stub):
        b = bytearray(stub)
        b[spots[0]:spots[0] + 4] = bytes(4)
        b[spots[1]:spots[1] + 8] = bytes(8)
        stub = bytes(b)
    return hashlib.sha256(stub).hexdigest()


def find_footer(data):
    """offset where the 24-byte footer ends (the file's end, or just before a signed exe's certificate table)"""
    if len(data) > 24 and data[-8:] == b"RRTPACK1":
        return len(data)
    spots = pe_spots(data)
    if not spots:
        return None
    va, size = spots[2], spots[3]
    if not va or not size or va & 7 or va + size > len(data) or len(data) - (va + size) >= 8:
        return None
    for k in range(8):
        at = va - 24 - k
        if at > 0 and data[at + 16:at + 24] == b"RRTPACK1" and not any(data[at + 24:va]):
            return at + 24
    return None


def main():
    if len(sys.argv) not in (2, 3):
        sys.exit(__doc__)
    data = open(sys.argv[1], "rb").read()
    ok = True
    end = find_footer(data)
    if end is None:
        sys.exit("no RR Turbo package index in %s (not a release exe?)" % sys.argv[1])
    ioff, isize = struct.unpack_from("<QQ", data, end - 24)
    if ioff + isize + 24 != end:
        sys.exit("the package index is damaged")
    lines = data[ioff:ioff + isize].decode("utf-8").split("\n")[:-1]
    body, seal, sig, exe_line, files = "", None, None, None, []
    for line in lines:
        c = line.split("\t")
        if c[0] == "#seal":
            seal = c
            continue
        if c[0] == "#sig":   # the release signature (of the seal); like the seal, not part of what the seal covers
            sig = c
            continue
        body += line + "\n"
        if c[0] == "#exe":
            exe_line = c
        elif c[0] == "#build":
            print("build:", " ".join(c[1:]))
        elif not c[0].startswith("#"):
            files.append(c)
    if not seal or not exe_line:
        sys.exit("the package index has no seal or no #exe line")
    sealed = hashlib.sha256((seal[1] + "\n" + body).encode("utf-8")).hexdigest() == seal[2]
    print("seal matches the index:", "yes" if sealed else "NO")
    print("release signature:", "present (the DLLs check it against the project's key)" if sig else "none (unsigned build)")
    ok &= sealed
    bad = [c[0] for c in files if hashlib.sha256(data[int(c[2]):int(c[2]) + int(c[1])]).hexdigest() != c[4]]
    print("packed files:", len(files), "- all match the index" if not bad else "- DIFFERENT: " + ", ".join(bad))
    ok &= not bad
    size = int(exe_line[1])
    stub = stub_hash(data[:size])
    print("launcher stub: %d bytes, sha256 %s" % (size, stub))
    print("stub matches the index's #exe:", "yes" if stub == exe_line[2] else "NO")
    ok &= stub == exe_line[2]
    if len(sys.argv) == 3:
        mine = stub_hash(open(sys.argv[2], "rb").read())
        print("your build:                  sha256 %s" % mine)
        print("the release's launcher is this source:", "YES" if mine == stub else "NO (different source or toolset?)")
        ok &= mine == stub
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
