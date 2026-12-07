# SBU image format, version 1

SBU is an openly documented, little-endian extent container. All integers are unsigned. Bytes not covered by an extent decode to zero. A full SBU must cover every logical byte without gaps; a compact SBU may omit free filesystem clusters. These zeros describe the restored image, not the original contents of omitted free space.

## File layout

`256-byte header | record header + payload ... | index`

The initial header is unfinished. The writer flushes all records and the index before replacing it with a finished header. Interrupted `.partial` files are not accepted as complete images. There are no trailing sections or unindexed payload bytes in version 1.

### Header (256 bytes)

| Offset | Size | Meaning |
|---:|---:|---|
| 0 | 8 | ASCII `SBUIMG1` followed by NUL |
| 8 | 4 | Format version, exactly 1 |
| 12 | 4 | Header size, exactly 256 |
| 16 | 4 | Flags: bit 0 finished; bit 1 compact; bit 2 contains unreadable source data |
| 20 | 4 | Reserved, writer sets zero |
| 24 | 8 | Logical decoded device/partition size |
| 32 | 4 | Logical sector size, power of two, 512 to 65536 |
| 36 | 4 | Preferred block size hint, currently 4194304 |
| 40 | 8 | Number of extent records/index entries |
| 48 | 8 | File offset of index |
| 56 | 8 | Index byte length, exactly record count × 24 |
| 64 | 8 | Number of unreadable logical bytes replaced with zeros |
| 72 | 8 | Reserved, zero |
| 80 | 32 | SHA-256 of exact index bytes |
| 112 | 140 | Reserved, zero |
| 252 | 4 | Standard IEEE CRC-32 of bytes 0 through 251 |

Unknown versions/flag bits, unfinished headers and a bad header CRC are refused. Logical size must be nonzero and sector aligned. The damage flag must agree with the unreadable-byte count. The count cannot exceed logical size.

### Record header (64 bytes)

| Offset | Size | Meaning |
|---:|---:|---|
| 0 | 8 | Logical output offset |
| 8 | 4 | Decoded extent length |
| 12 | 4 | Stored payload length |
| 16 | 4 | Codec: 0 raw, 1 independent Zstandard frame |
| 20 | 4 | Flags: 0 normal, 1 extent contains zero-filled unreadable bytes |
| 24 | 32 | SHA-256 of the entire decoded extent |
| 56 | 4 | Reserved, zero |
| 60 | 4 | IEEE CRC-32 of bytes 0 through 59 |

The payload immediately follows this header. Extent offset and decoded length must be sector aligned. Decoded length is 1 to 16777216 bytes; the default writer uses its configured 1/4/8/16 MB buffer. Raw payload length must equal decoded length. Compressed payloads must decode to exactly the declared length. The reader validates the SHA-256 before returning that extent to a caller.

### Index entry (24 bytes)

| Offset | Size | Meaning |
|---:|---:|---|
| 0 | 8 | Logical extent offset |
| 8 | 8 | File offset of its 64-byte record header |
| 16 | 4 | Decoded length |
| 20 | 4 | Stored payload length |

Index entries and payload records are ordered by logical offset and file offset. Logical extents do not overlap. Payload records are contiguous from byte 256 to the beginning of the index. The index ends exactly at EOF. Every indexed field must agree with its record header. There can be at most 4,194,304 entries. All arithmetic and bounds are validated before allocation or I/O.

## Partition metadata

MBR/GPT and filesystem metadata are stored as ordinary logical extents. Disk gaps, hidden/unknown partitions and boot regions are retained. The partition list is reconstructed from those bytes, avoiding a second conflicting layout representation. A partition-only image has logical offset zero at the beginning of that partition and does not invent an outer partition table.

## Companion files

- `.sha256` (or selected hash algorithm): checksum of the complete stored SBU file, in `hex  filename` text form.
- `.layout.txt`: lists which partition allocation maps were used and which required full copying.
- `.bad.csv`: `offset,length` rows for exact zero-filled unreadable ranges. Keep it with a damaged-source image. SBU itself stores total damage count and containing-extent flags; it does not embed per-sector retry history.

Checksums detect accidental corruption. They do not authenticate the publisher and are not a digital signature. SHA-1/MD5 sidecars are compatibility options; record and index checksums always use SHA-256.
