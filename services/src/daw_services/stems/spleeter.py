# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""Spleeter 4 stems (Deezer), run in PyTorch.

The separator of Proof Studio, in place of HTDemucs,
whose weights are given "for research purpose" only. Spleeter's code and
pre-trained models are "distributed under a MIT license" (its authors, JOSS
2020, doi:10.21105/joss.02154), trained on Deezer's own catalogues, never on
MUSDB. Its README names only the code; the question put to Deezer
(deezer/spleeter#898) has no answer yet.

The weights are Deezer's own release (`4stems.tar.gz`, v1.4.0, its digest
checked), downloaded on first use into the DAW's models folder, read without
TensorFlow (`checkpoint.py`) into the same network written here: four U-Nets,
one per stem, on the magnitude of a 4096-point STFT, whose outputs share the
mix by a ratio of their squares. The same numbers as Spleeter's own
TensorFlow graph, checked on one file.

One change from Spleeter's defaults: above 11 kHz, where its networks do not
look, each stem takes the mean of its mask over the bins below ("average")
rather than nothing ("zeros"), so that the four add up to the mix.
"""

from __future__ import annotations

import hashlib
import tarfile
import urllib.request
from dataclasses import dataclass
from pathlib import Path

import numpy as np

from daw_services import tls
from daw_services.langue import tr
from daw_services.stems import checkpoint
from daw_services.stems.audio import Audio

URL = "https://github.com/deezer/spleeter/releases/download/v1.4.0/4stems.tar.gz"
DIGEST = "3adb4a50ad4eb18c7c4d65fcf4cf2367a07d48408a5eb7d03cd20067429dfaa8"
SIGNATURE = "spleeter-4stems-3adb4a50"

SOURCES = ("vocals", "drums", "bass", "other")  # the order of the checkpoint's networks
RATE = 44100
FRAME = 4096
HOP = 1024
SPAN = 512  # frames a network sees at once
BINS = 1024  # bins a network sees, up to 11 kHz
FILTERS = (16, 32, 64, 128, 256, 512)


def weights(folder: Path, told=lambda megabytes: None) -> Path:
    """The checkpoint's prefix, downloaded and checked once; `told` hears its size before it comes, as
    HTDemucs says it (the first separation by the fast model said nothing under the clip)."""
    home = folder / "spleeter-4stems"
    prefix = home / "model"
    if Path(f"{prefix}.index").exists() and Path(f"{prefix}.data-00000-of-00001").exists():
        return prefix
    home.mkdir(parents=True, exist_ok=True)
    archive = home / "4stems.tar.gz.partiel"
    with (
        urllib.request.urlopen(URL, timeout=60, context=tls.context()) as response,
        archive.open("wb") as out,
    ):  # noqa: S310
        told(round(int(response.headers.get("Content-Length", 0)) / (1 << 20)))
        while chunk := response.read(1 << 20):
            out.write(chunk)
    digest = hashlib.sha256(archive.read_bytes()).hexdigest()
    if digest != DIGEST:
        archive.unlink()
        raise ValueError(
            tr(
                f"les poids de Spleeter téléchargés ne sont pas ceux de Deezer ({digest[:12]})",
                f"the Spleeter weights downloaded are not Deezer's ({digest[:12]})",
            )
        )
    with tarfile.open(archive) as bundle:
        for name in ("model.index", "model.data-00000-of-00001"):
            member = bundle.extractfile(name)
            if member is None:
                raise ValueError(
                    tr(
                        f"{name} manque dans l'archive de Spleeter",
                        f"{name} is missing from Spleeter's archive",
                    )
                )
            partial = home / f"{name}.partiel"
            partial.write_bytes(member.read())
            partial.replace(home / name)
    archive.unlink()
    return prefix


def _nets(prefix: Path):
    import torch

    tensors = checkpoint.read(prefix)

    def tensor(name: str):
        return torch.from_numpy(tensors[name])

    def suffix(index: int) -> str:
        return "" if index == 0 else f"_{index}"

    class UNet(torch.nn.Module):
        def __init__(self, stem: int):
            super().__init__()
            ins = (2, *FILTERS[:-1])
            self.down = torch.nn.ModuleList(
                torch.nn.Conv2d(a, b, 5, stride=2) for a, b in zip(ins, FILTERS, strict=True)
            )
            self.down_norm = torch.nn.ModuleList(torch.nn.BatchNorm2d(c, eps=1e-3) for c in FILTERS)
            outs = (256, 128, 64, 32, 16, 1)
            ups_in = (512, 512, 256, 128, 64, 32)
            self.up = torch.nn.ModuleList(
                torch.nn.ConvTranspose2d(a, b, 5, stride=2) for a, b in zip(ups_in, outs, strict=True)
            )
            self.up_norm = torch.nn.ModuleList(torch.nn.BatchNorm2d(c, eps=1e-3) for c in outs)
            self.last = torch.nn.Conv2d(1, 2, 4, dilation=2)

            # Keras names layers in the order they are made: per stem six
            # convolutions, six transposed ones, the last convolution; twelve
            # normalisations, the encoder's then the decoder's.
            convs = [f"conv2d{suffix(7 * stem + index)}" for index in range(7)]
            deconvs = [f"conv2d_transpose{suffix(6 * stem + index)}" for index in range(6)]
            norms = [f"batch_normalization{suffix(12 * stem + index)}" for index in range(12)]
            with torch.no_grad():
                for layer, name in zip([*self.down, self.last], [*convs[:6], convs[6]], strict=True):
                    layer.weight.copy_(tensor(f"{name}/kernel").permute(3, 2, 0, 1))
                    layer.bias.copy_(tensor(f"{name}/bias"))
                for layer, name in zip(self.up, deconvs, strict=True):
                    layer.weight.copy_(tensor(f"{name}/kernel").permute(3, 2, 0, 1))
                    layer.bias.copy_(tensor(f"{name}/bias"))
                for layer, name in zip([*self.down_norm, *self.up_norm], norms, strict=True):
                    layer.weight.copy_(tensor(f"{name}/gamma"))
                    layer.bias.copy_(tensor(f"{name}/beta"))
                    layer.running_mean.copy_(tensor(f"{name}/moving_mean"))
                    layer.running_var.copy_(tensor(f"{name}/moving_variance"))

        def forward(self, x):
            pad = torch.nn.functional.pad
            elu = torch.nn.functional.elu
            # TensorFlow's "same" padding at stride 2 on even sizes: one
            # before, two after; a transposed layer crops the same.
            skips = []
            out = x
            for index, (conv, norm) in enumerate(zip(self.down, self.down_norm, strict=True)):
                raw = conv(pad(out, (1, 2, 1, 2)))
                skips.append(raw)
                if index < 5:
                    out = elu(norm(raw))
            out = skips[-1]
            for index, (deconv, norm) in enumerate(zip(self.up, self.up_norm, strict=True)):
                grown = deconv(out)
                height, width = 2 * out.shape[2], 2 * out.shape[3]
                grown = norm(elu(grown[:, :, 1 : 1 + height, 1 : 1 + width]))
                out = torch.cat([skips[4 - index], grown], dim=1) if index < 5 else grown
            mask = torch.sigmoid(self.last(pad(out, (3, 3, 3, 3))))
            return mask * x

    nets = [UNet(stem).eval() for stem in range(len(SOURCES))]
    return nets


def _stft(signal):
    """TensorFlow's: frames from the start, the end padded, a periodic Hann window."""
    import torch

    frames = -(-signal.shape[-1] // HOP)
    padded = torch.nn.functional.pad(signal, (0, (frames - 1) * HOP + FRAME - signal.shape[-1]))
    window = torch.hann_window(FRAME, periodic=True, dtype=signal.dtype)
    return torch.fft.rfft(padded.unfold(-1, FRAME, HOP) * window)


def _istft(spectrum, length: int):
    """Overlap-add of the windowed frames, times 2/3: a Hann window squared at a
    quarter hop sums to 1.5."""
    import torch

    window = torch.hann_window(FRAME, periodic=True, dtype=torch.float64)
    frames = torch.fft.irfft(spectrum, n=FRAME).to(torch.float64) * window
    count = frames.shape[-2]
    out = torch.zeros((*frames.shape[:-2], (count - 1) * HOP + FRAME), dtype=torch.float64)
    for index in range(count):
        out[..., index * HOP : index * HOP + FRAME] += frames[..., index, :]
    return (out * (2.0 / 3.0))[..., :length]


def separate(nets, samples: np.ndarray, progress=lambda value: None, extension: str = "average") -> list:
    """The four stems of stereo `samples` (2, frames) at 44.1 kHz, in SOURCES' order."""
    import torch

    length = samples.shape[1]
    # Spleeter puts a frame of silence before the song, and takes it off after.
    signal = torch.from_numpy(np.concatenate([np.zeros((2, FRAME), np.float32), samples], axis=1))
    spectrum = _stft(signal)  # (2, time, 2049)
    time = spectrum.shape[1]
    segments = -(-time // SPAN)
    magnitude = torch.nn.functional.pad(spectrum.abs()[:, :, :BINS], (0, 0, 0, segments * SPAN - time))
    batch = magnitude.reshape(2, segments, SPAN, BINS).permute(1, 0, 2, 3).contiguous()

    estimates = []
    with torch.no_grad():
        for stem, net in enumerate(nets):
            parts = []
            for start in range(0, segments, 4):
                parts.append(net(batch[start : start + 4]))
                progress(0.9 * (stem + min(segments, start + 4) / segments) / len(nets))
            estimates.append(torch.cat(parts).permute(1, 0, 2, 3).reshape(2, segments * SPAN, BINS)[:, :time])

    squares = [estimate**2 for estimate in estimates]
    total = sum(squares) + 1e-10
    stems = []
    for square in squares:
        mask = (square + 1e-10 / len(squares)) / total
        rest = spectrum.shape[2] - BINS
        if extension == "average":
            above = mask.mean(dim=2, keepdim=True).expand(-1, -1, rest)
        else:
            above = torch.zeros((2, time, rest), dtype=mask.dtype)
        mask = torch.cat([mask, above], dim=2)
        wave = _istft(spectrum * mask, FRAME + length)[:, FRAME:]
        stems.append(wave.to(torch.float32).numpy())
    progress(1.0)
    return stems


@dataclass
class SpleeterSeparator:
    folder: Path
    told: object = None  # hears the size of the weights before they are downloaded

    def signature(self) -> str:
        return SIGNATURE

    def separate(self, audio: Audio, progress) -> dict[str, Audio]:
        import torch
        import torchaudio

        progress(0.0)
        nets = _nets(weights(self.folder, self.told or (lambda megabytes: None)))
        samples = torch.from_numpy(np.ascontiguousarray(audio.samples, dtype=np.float32))
        channels = samples.shape[0]
        if channels == 1:
            samples = samples.repeat(2, 1)
        elif channels > 2:
            samples = samples[:2]
        if audio.rate != RATE:
            samples = torchaudio.functional.resample(samples, audio.rate, RATE)
        stems = separate(nets, samples.numpy(), progress)

        out = {}
        for name, stem in zip(SOURCES, stems, strict=True):
            back = torch.from_numpy(stem)
            if audio.rate != RATE:
                back = torchaudio.functional.resample(back, RATE, audio.rate)
            if channels == 1:
                back = back.mean(dim=0, keepdim=True)
            out[name] = Audio(back.numpy().astype(np.float32), audio.rate)
        return out
