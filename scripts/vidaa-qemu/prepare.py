"""Build the QEMU boot files and GPT metadata for a dumped Hisense eMMC."""

import argparse
import csv
import gzip
import hashlib
import shutil
import stat
import struct
import subprocess
import tarfile
import tempfile
import urllib.request
import uuid
import zlib
from pathlib import Path


KERNEL_VERSION = "4.19.0-27-armmp"
KERNEL = (
    ("https://archive.debian.org/debian-security/",),
    f"pool/updates/main/l/linux/linux-image-{KERNEL_VERSION}_4.19.316-1_armhf.deb",
    "ffa767b7e1dd4f52072e9a0e2404f495262da0126b39aca25467e72b1e3809ef",
)
BUSYBOX = (
    ("https://deb.debian.org/debian/", "https://snapshot.debian.org/archive/debian/20261129T000000Z/"),
    "pool/main/b/busybox/busybox-static_1.37.0-6+b9_armhf.deb",
    "8b35210e08d559ecc0ddb660dd96f6f9694f69eb27f1dc608f5eeda56d94509e",
)
MODULES = (
    "drivers/virtio/virtio",
    "drivers/virtio/virtio_ring",
    "drivers/virtio/virtio_pci",
    "drivers/block/virtio_blk",
    "drivers/virtio/virtio_mmio",
    "lib/xxhash",
    "lib/zstd/zstd_decompress",
    "fs/squashfs/squashfs",
    "fs/overlayfs/overlay",
    "fs/jbd2/jbd2",
    "fs/mbcache",
    "fs/crypto/fscrypto",
    "lib/crc16",
    "crypto/crc32c_generic",
    "fs/ext4/ext4",
    "drivers/android/binder_linux",
    "net/netfilter/x_tables",
    "net/ipv4/netfilter/ip_tables",
    "net/ipv4/netfilter/iptable_filter",
    "drivers/gpu/drm/drm",
    "drivers/gpu/drm/ttm/ttm",
    "drivers/gpu/drm/drm_kms_helper",
    "drivers/gpu/drm/virtio/virtio-gpu",
)
SECTOR_SIZE = 512
GPT_ENTRIES = 128
GPT_ENTRY_SIZE = 128
GPT_TABLE_SECTORS = GPT_ENTRIES * GPT_ENTRY_SIZE // SECTOR_SIZE
LINUX_FILESYSTEM = uuid.UUID("0fc63daf-8483-4772-8e79-3d69d8477de4")


def digest(path):
    checksum = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            checksum.update(chunk)
    return checksum.hexdigest()


def download_package(cache, mirrors, filename, checksum):
    package = cache / Path(filename).name
    if package.is_file() and digest(package) == checksum:
        return package

    for mirror in mirrors:
        url = mirror + filename
        print(f"Fetching {url}", flush=True)
        try:
            with tempfile.NamedTemporaryFile(dir=cache, delete=False) as output:
                temporary = Path(output.name)
                try:
                    with urllib.request.urlopen(url, timeout=60) as source:
                        shutil.copyfileobj(source, output)
                    output.close()
                    if digest(temporary) != checksum:
                        raise ValueError("SHA-256 mismatch")
                    temporary.replace(package)
                    return package
                finally:
                    temporary.unlink(missing_ok=True)
        except (OSError, ValueError) as error:
            print(f"Download failed: {error}", flush=True)
    raise ValueError(f"could not download a verified copy of {package.name}")


def package_files(package, names):
    paths = set(names)
    contents = {}
    with subprocess.Popen(["dpkg-deb", "--fsys-tarfile", package], stdout=subprocess.PIPE) as process:
        with tarfile.open(fileobj=process.stdout, mode="r|") as archive:
            for member in archive:
                name = member.name.removeprefix("./")
                if name in paths and member.isfile():
                    with archive.extractfile(member) as stream:
                        contents[name] = stream.read()
        # Consume the rest of the tar stream before waiting for dpkg-deb.
        while process.stdout.read(65536):
            pass
        if process.wait() != 0:
            raise ValueError(f"could not read {package.name}")
    if missing := paths.difference(contents):
        raise ValueError(f"files missing from {package.name}: {', '.join(sorted(missing))}")
    return contents


def read_partitions(path, sectors):
    partitions = {}
    first_usable = 2 + GPT_TABLE_SECTORS
    last_usable = sectors - 2 - GPT_TABLE_SECTORS
    with path.open(newline="", encoding="utf-8-sig") as stream:
        reader = csv.DictReader(stream)
        if reader.fieldnames != ["name", "start", "sectors"]:
            raise ValueError(f"{path} must have name,start,sectors columns")
        for row in reader:
            name = row["name"] or ""
            if not name.startswith("mmcblk0p") or not name[8:].isdecimal():
                raise ValueError(f"invalid partition name in {path}: {name!r}")
            number = int(name[8:])
            try:
                start, length = int(row["start"]), int(row["sectors"])
            except (TypeError, ValueError) as error:
                raise ValueError(f"invalid start or sector count for {name} in {path}") from error
            end = start + length - 1
            if number in partitions or not 1 <= number <= GPT_ENTRIES:
                raise ValueError(f"invalid or duplicate partition number: {name}")
            if length <= 0 or start < first_usable or end > last_usable:
                raise ValueError(f"partition {name} does not fit between the GPT tables")
            partitions[number] = (start, end)
    ranges = sorted(partitions.values())
    for (_, end), (next_start, _) in zip(ranges, ranges[1:]):
        if end >= next_start:
            raise ValueError(f"overlapping partition ranges in {path}")
    return partitions


def gpt_header(current, other, table_lba, sectors, disk_guid, table_crc):
    header = bytearray(struct.pack(
        "<8sIIIIQQQQ16sQIII", b"EFI PART", 0x10000, 92, 0, 0,
        current, other, 2 + GPT_TABLE_SECTORS, sectors - 2 - GPT_TABLE_SECTORS,
        disk_guid, table_lba, GPT_ENTRIES, GPT_ENTRY_SIZE, table_crc,
    ))
    struct.pack_into("<I", header, 16, zlib.crc32(header))
    return header.ljust(SECTOR_SIZE, b"\0")


def build_flash_overlay(dump, output, slot):
    image = dump / "mmcblk0.img"
    sectors, remainder = divmod(image.stat().st_size, SECTOR_SIZE)
    if remainder or sectors <= 3 + 2 * GPT_TABLE_SECTORS:
        raise ValueError(f"invalid eMMC image size: {image}")
    partitions = read_partitions(dump / "parts.csv", sectors)
    root = 19 if slot == "a" else 20
    if root not in partitions:
        raise ValueError(f"rootfs partition mmcblk0p{root} is missing from parts.csv")
    with image.open("rb") as stream:
        stream.seek(partitions[root][0] * SECTOR_SIZE)
        if stream.read(4) != b"hsqs":
            raise ValueError(f"mmcblk0p{root} is not a SquashFS image; check the dump and slot")

    table = bytearray(GPT_ENTRIES * GPT_ENTRY_SIZE)
    for number, (start, end) in partitions.items():
        struct.pack_into(
            "<16s16sQQQ72s", table, (number - 1) * GPT_ENTRY_SIZE,
            LINUX_FILESYSTEM.bytes_le, uuid.uuid4().bytes_le, start, end, 0,
            f"mmcblk0p{number}".encode("utf-16-le"),
        )
    mbr = bytearray(SECTOR_SIZE)
    struct.pack_into("<B3sB3sII", mbr, 446, 0, b"\x00\x02\x00", 0xEE,
                     b"\xff\xff\xff", 1, min(sectors - 1, 0xFFFFFFFF))
    mbr[-2:] = b"\x55\xaa"
    disk_guid = uuid.uuid4().bytes_le
    table_crc = zlib.crc32(table)
    backup_lba = sectors - 1 - GPT_TABLE_SECTORS
    primary = gpt_header(1, sectors - 1, 2, sectors, disk_guid, table_crc)
    backup = gpt_header(sectors - 1, 1, backup_lba, sectors, disk_guid, table_crc)
    start_data = mbr + primary + table
    end_data = table + backup
    (output / "gpt-start.bin").write_bytes(start_data)
    (output / "gpt-end.bin").write_bytes(end_data)

    overlay = "flash.qcow2"
    subprocess.run(
        ["qemu-img", "create", "-q", "-f", "qcow2", "-F", "raw", "-b", image, overlay],
        cwd=output, check=True,
    )
    # qemu-io on Windows opens its write-pattern file in text mode.
    subprocess.run([
        "qemu-io", "-f", "qcow2",
        "-c", f"write -q -s gpt-start.bin 0 {len(start_data)}",
        "-c", f"write -q -s gpt-end.bin {backup_lba * SECTOR_SIZE} {len(end_data)}",
        overlay,
    ], cwd=output, check=True)


def write_initramfs(path, entries):
    """Write a newc archive without needing host mknod privileges or cpio."""
    with gzip.open(path, "wb", compresslevel=1) as archive:
        for inode, (name, mode, data, device) in enumerate(entries, 1):
            encoded_name = name.encode() + b"\0"
            fields = (inode, mode, 0, 0, 1, 0, len(data), 0, 0, *device, len(encoded_name), 0)
            archive.write(b"070701" + "".join(f"{field:08x}" for field in fields).encode())
            archive.write(encoded_name)
            archive.write(b"\0" * (-(110 + len(encoded_name)) % 4))
            archive.write(data)
            archive.write(b"\0" * (-len(data) % 4))


def build_boot_files(cache, output):
    module_dir = f"lib/modules/{KERNEL_VERSION}/kernel"
    module_paths = [f"{module_dir}/{module}.ko" for module in MODULES]
    kernel_path = f"boot/vmlinuz-{KERNEL_VERSION}"
    kernel_files = package_files(download_package(cache, *KERNEL), [kernel_path, *module_paths])
    (output / "kernel").write_bytes(kernel_files[kernel_path])
    busybox_path = "usr/bin/busybox"
    busybox = package_files(download_package(cache, *BUSYBOX), [busybox_path])[busybox_path]
    source = Path(__file__).resolve().parent
    entries = [(name, stat.S_IFDIR | 0o755, b"", (0, 0))
               for name in ("bin", "dev", "modules", "guest")]
    entries.append(("dev/console", stat.S_IFCHR | 0o600, b"", (5, 1)))
    entries.append(("bin/busybox", stat.S_IFREG | 0o755, busybox, (0, 0)))
    for archive_name, script in (("init", "init.sh"), ("guest/console", "console.sh")):
        data = (source / script).read_bytes().replace(b"\r\n", b"\n")
        entries.append((archive_name, stat.S_IFREG | 0o755, data, (0, 0)))
    for index, module_path in enumerate(module_paths):
        name = f"modules/{index:02d}-{Path(module_path).name}"
        entries.append((name, stat.S_IFREG | 0o644, kernel_files[module_path], (0, 0)))
    entries.append(("TRAILER!!!", 0, b"", (0, 0)))
    write_initramfs(output / "initramfs.gz", entries)


def wsl_path(windows_path):
    return Path(subprocess.check_output(["wslpath", "-u", windows_path], text=True).strip())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dump", help="Windows path to the directory containing mmcblk0.img and parts.csv")
    parser.add_argument("cache", help="Windows path to the dependency cache")
    parser.add_argument("output", help="Windows path to the launcher's temporary directory")
    parser.add_argument("slot", choices=("a", "b"))
    args = parser.parse_args()
    try:
        tools = ("qemu-img", "qemu-io", "dpkg-deb")
        if missing := [tool for tool in tools if shutil.which(tool) is None]:
            raise ValueError(f"missing in WSL: {', '.join(missing)} (install qemu-utils and dpkg)")
        dump, cache, output = map(wsl_path, (args.dump, args.cache, args.output))
        build_flash_overlay(dump, output, args.slot)
        cache.mkdir(parents=True, exist_ok=True)
        build_boot_files(cache, output)
    except (OSError, ValueError, tarfile.TarError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"VIDAA setup: {error}\n")


if __name__ == "__main__":
    main()
