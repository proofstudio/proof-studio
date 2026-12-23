# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""Reads a TensorFlow checkpoint without TensorFlow.

Spleeter's weights are published by Deezer as a TensorFlow 1 checkpoint
(a "tensor bundle"): `model.index`, a LevelDB table naming each tensor with
its type, shape and place, and `model.data-00000-of-00001`, their bytes.
TensorFlow is a large dependency for reading a few hundred float arrays,
and its wheels lag behind Python, so the table is read here: its footer, its
index block, its data blocks, and each entry's protocol buffer.

Only what a published model needs: one shard, float32 tensors, no slices.
"""

from __future__ import annotations

import struct
from dataclasses import dataclass
from pathlib import Path

import numpy as np

from daw_services.langue import tr

_MAGIC = 0xDB4775248B80FB57
_FOOTER = 48
_FLOAT = 1  # DT_FLOAT


def _varint(data: bytes, at: int) -> tuple[int, int]:
    value = 0
    shift = 0
    while True:
        byte = data[at]
        at += 1
        value |= (byte & 0x7F) << shift
        if byte < 0x80:
            return value, at
        shift += 7


def _block(table: bytes, offset: int, size: int) -> list[tuple[bytes, bytes]]:
    """A block's entries, keys rebuilt from their shared prefixes."""
    compression = table[offset + size]
    if compression != 0:
        raise ValueError(
            tr(
                f"bloc compressé ({compression}) : non pris en charge",
                f"compressed block ({compression}): not supported",
            )
        )
    data = table[offset : offset + size]
    restarts = struct.unpack_from("<I", data, size - 4)[0]
    end = size - 4 - 4 * restarts
    entries = []
    key = b""
    at = 0
    while at < end:
        shared, at = _varint(data, at)
        unshared, at = _varint(data, at)
        length, at = _varint(data, at)
        key = key[:shared] + data[at : at + unshared]
        at += unshared
        entries.append((key, data[at : at + length]))
        at += length
    return entries


@dataclass
class _Entry:
    dtype: int = 0
    shape: tuple[int, ...] = ()
    shard: int = 0
    offset: int = 0
    size: int = 0
    sliced: bool = False


def _entry(data: bytes) -> _Entry:
    """A BundleEntryProto: dtype 1, shape 2, shard 3, offset 4, size 5, crc 6, slices 7."""
    entry = _Entry()
    dims: list[int] = []
    at = 0
    while at < len(data):
        tag, at = _varint(data, at)
        field, wire = tag >> 3, tag & 7
        if wire == 0:
            value, at = _varint(data, at)
            if field == 1:
                entry.dtype = value
            elif field == 3:
                entry.shard = value
            elif field == 4:
                entry.offset = value
            elif field == 5:
                entry.size = value
        elif wire == 2:
            length, at = _varint(data, at)
            body = data[at : at + length]
            at += length
            if field == 2:
                dims.extend(_dims(body))
            elif field == 7:
                entry.sliced = True
        elif wire == 5:
            at += 4
        elif wire == 1:
            at += 8
        else:
            raise ValueError(
                tr(f"protobuf : type de champ {wire} inattendu", f"protobuf: unexpected field type {wire}")
            )
    entry.shape = tuple(dims)
    return entry


def _dims(shape: bytes) -> list[int]:
    """A TensorShapeProto's sizes: dim 2, each a message whose size is field 1."""
    sizes = []
    at = 0
    while at < len(shape):
        tag, at = _varint(shape, at)
        if tag & 7 == 2:
            length, at = _varint(shape, at)
            dim = shape[at : at + length]
            at += length
            if tag >> 3 == 2:
                size = 0
                inner = 0
                while inner < len(dim):
                    inner_tag, inner = _varint(dim, inner)
                    if inner_tag & 7 == 0:
                        value, inner = _varint(dim, inner)
                        if inner_tag >> 3 == 1:
                            size = value
                    else:
                        length, inner = _varint(dim, inner)
                        inner += length
                sizes.append(size)
        elif tag & 7 == 0:
            _, at = _varint(shape, at)
        else:
            raise ValueError(tr("forme de tenseur illisible", "unreadable tensor shape"))
    return sizes


def read(prefix: Path) -> dict[str, np.ndarray]:
    """Every float tensor of the checkpoint `prefix` (`…/model`), by name."""
    table = Path(f"{prefix}.index").read_bytes()
    footer = table[-_FOOTER:]
    if struct.unpack_from("<Q", footer, _FOOTER - 8)[0] != _MAGIC:
        raise ValueError(
            tr("ce n'est pas un index de checkpoint TensorFlow", "not the index of a TensorFlow checkpoint")
        )
    _, at = _varint(footer, 0)
    _, at = _varint(footer, at)  # the metaindex, unused
    index_offset, at = _varint(footer, at)
    index_size, at = _varint(footer, at)

    data = Path(f"{prefix}.data-00000-of-00001").read_bytes()
    tensors = {}
    for _, handle in _block(table, index_offset, index_size):
        offset, at = _varint(handle, 0)
        size, _ = _varint(handle, at)
        for key, value in _block(table, offset, size):
            if not key:
                continue  # the bundle's header
            entry = _entry(value)
            if entry.dtype != _FLOAT:
                continue  # the global step and the like
            if entry.shard != 0 or entry.sliced:
                raise ValueError(
                    tr(
                        f"{key.decode()} : tenseur partagé ou découpé, non pris en charge",
                        f"{key.decode()}: shared or sliced tensor, not supported",
                    )
                )
            count = int(np.prod(entry.shape)) if entry.shape else 1
            if entry.size != 4 * count:
                raise ValueError(
                    tr(
                        f"{key.decode()} : {entry.size} octets pour {count} nombres",
                        f"{key.decode()}: {entry.size} bytes for {count} numbers",
                    )
                )
            array = np.frombuffer(data, dtype="<f4", count=count, offset=entry.offset)
            tensors[key.decode()] = array.reshape(entry.shape).copy()
    return tensors
