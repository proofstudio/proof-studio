# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""A TensorFlow checkpoint read without TensorFlow (stems/checkpoint.py).

The fixture was written by TensorFlow 2.9's tf.compat.v1 Saver, as Spleeter's
weights were: two float variables of known values and the global step, an
int64 the reader leaves out.
"""

from pathlib import Path

import numpy as np
import pytest

from daw_services.stems import checkpoint

FIXTURE = Path(__file__).parent / "fixtures" / "checkpoint" / "model"


def test_every_float_tensor_is_read_with_its_shape_and_values() -> None:
    tensors = checkpoint.read(FIXTURE)

    assert sorted(tensors) == ["conv2d/bias", "conv2d/kernel"]
    assert tensors["conv2d/kernel"].shape == (2, 3, 1, 4)
    assert np.array_equal(tensors["conv2d/kernel"], np.arange(24, dtype=np.float32).reshape(2, 3, 1, 4) / 8)
    assert np.array_equal(tensors["conv2d/bias"], np.array([-1.5, 0.25, 3.0, 1e-7], np.float32))


def test_a_file_that_is_not_a_checkpoint_is_refused(tmp_path: Path) -> None:
    (tmp_path / "model.index").write_bytes(b"\0" * 64)
    (tmp_path / "model.data-00000-of-00001").write_bytes(b"")
    with pytest.raises(ValueError, match="checkpoint"):
        checkpoint.read(tmp_path / "model")
