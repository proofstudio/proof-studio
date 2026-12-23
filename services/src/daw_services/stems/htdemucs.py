# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""HTDemucs (Meta), run in PyTorch.

The best separator measured on the reference laptop: of those that separate three minutes in ten on
a four-core laptop, the highest SDR on MUSDB18. SCNet XL IHF, BS-RoFormer and
BS-RoFormer SW separate better and take three to six times as long there.

The network is Hybrid Transformer Demucs (Rouard, Massa, Défossez, "Hybrid
Transformers for Music Source Separation", ICASSP 2023), as written in Meta's
demucs 4.0 (MIT, Copyright (c) Meta Platforms, Inc. and affiliates;
htdemucs.py, hdemucs.py, demucs.py, transformer.py, spec.py, apply.py), for
inference only and with the options its published model uses, the names of
its layers kept so that its checkpoint loads as it is. The song is cut as
Meta's `apply_model` cuts it: windows of the training length (7.8 s), a
quarter overlapped, weighted by a triangle, no random shifts (a separation
is the same each time).

The weights are Meta's `htdemucs` (`955717e8-8726e21a.th`, trained on
MUSDB18-HQ and 800 songs of their own), which their author gives "for
research purpose" only (demucs issues #267, #327, #508): listed in
docs/third-party-licenses.md. Downloaded on first use into the DAW's models
folder, their digest checked, read by torch.load(weights_only=True): a
checkpoint is a pickle, and no code in it is ever run; the one class it
names is this file's.
"""

from __future__ import annotations

import hashlib
import math
import urllib.request
from dataclasses import dataclass
from fractions import Fraction
from pathlib import Path

import numpy as np

from daw_services import tls
from daw_services.langue import tr
from daw_services.stems.audio import Audio

URL = "https://dl.fbaipublicfiles.com/demucs/hybrid_transformer/955717e8-8726e21a.th"
DIGEST = "8726e21a993978c7ba086d3872e7608d7d5bfca646ca4aca459ffda844faa8b4"
SIGNATURE = "htdemucs-955717e8"
MEGABYTES = 84

RATE = 44100
OVERLAP = 0.25


def weights(folder: Path, told=lambda megabytes: None) -> Path:
    """The checkpoint, downloaded and checked once; `told` hears its size before it comes."""
    path = folder / "htdemucs" / "955717e8-8726e21a.th"
    if path.exists():
        return path
    told(MEGABYTES)
    path.parent.mkdir(parents=True, exist_ok=True)
    partial = path.with_suffix(".partiel")
    with (
        urllib.request.urlopen(URL, timeout=60, context=tls.context()) as response,
        partial.open("wb") as out,
    ):  # noqa: S310
        while chunk := response.read(1 << 20):
            out.write(chunk)
    digest = hashlib.sha256(partial.read_bytes()).hexdigest()
    if digest != DIGEST:
        partial.unlink()
        raise ValueError(
            tr(
                f"les poids d'HTDemucs téléchargés ne sont pas ceux de Meta ({digest[:12]})",
                f"the HTDemucs weights downloaded are not Meta's ({digest[:12]})",
            )
        )
    partial.replace(path)
    return path


def _modules():
    import torch
    from torch import nn
    from torch.nn import functional as F  # noqa: N812

    def pad1d(x, paddings, mode="constant"):
        """F.pad, reflecting even a signal shorter than the padding (zeros first, on its right)."""
        left, right = paddings
        if mode == "reflect" and x.shape[-1] <= max(left, right):
            extra = max(left, right) - x.shape[-1] + 1
            extra_right = min(right, extra)
            x = F.pad(x, (extra - extra_right, extra_right))
            left, right = left - (extra - extra_right), right - extra_right
        return F.pad(x, (left, right), mode)

    def spectro(x, nfft, hop):
        *other, length = x.shape
        z = torch.stft(
            x.reshape(-1, length),
            nfft,
            hop,
            window=torch.hann_window(nfft).to(x),
            win_length=nfft,
            normalized=True,
            center=True,
            return_complex=True,
            pad_mode="reflect",
        )
        return z.view(*other, *z.shape[-2:])

    def ispectro(z, hop, length):
        *other, freqs, frames = z.shape
        nfft = 2 * freqs - 2
        x = torch.istft(
            z.view(-1, freqs, frames),
            nfft,
            hop,
            window=torch.hann_window(nfft).to(z.real),
            win_length=nfft,
            normalized=True,
            length=length,
            center=True,
        )
        return x.view(*other, x.shape[-1])

    class LayerScale(nn.Module):
        def __init__(self, channels, last=False):
            super().__init__()
            self.last = last
            self.scale = nn.Parameter(torch.zeros(channels))

        def forward(self, x):
            return self.scale * x if self.last else self.scale[:, None] * x

    class DConv(nn.Module):
        """Dilated convolutions in a residual branch, on a `compress`-th of the channels."""

        def __init__(self, channels, depth, compress):
            super().__init__()
            hidden = int(channels / compress)
            self.layers = nn.ModuleList(
                nn.Sequential(
                    nn.Conv1d(channels, hidden, 3, dilation=2**d, padding=2**d),
                    nn.GroupNorm(1, hidden),
                    nn.GELU(),
                    nn.Conv1d(hidden, 2 * channels, 1),
                    nn.GroupNorm(1, 2 * channels),
                    nn.GLU(1),
                    LayerScale(channels),
                )
                for d in range(depth)
            )

        def forward(self, x):
            for layer in self.layers:
                x = x + layer(x)
            return x

    def norm(on, groups, channels):
        return nn.GroupNorm(groups, channels) if on else nn.Identity()

    class HEncLayer(nn.Module):
        def __init__(
            self,
            chin,
            chout,
            kernel_size,
            stride,
            norm_groups,
            freq,
            dconv,
            use_norm,
            pad,
            dconv_kw,
            empty=False,
        ):
            super().__init__()
            self.freq = freq
            self.stride = stride
            self.empty = empty
            pad = kernel_size // 4 if pad else 0
            if freq:
                self.conv = nn.Conv2d(chin, chout, [kernel_size, 1], [stride, 1], [pad, 0])
                klass = nn.Conv2d
            else:
                self.conv = nn.Conv1d(chin, chout, kernel_size, stride, pad)
                klass = nn.Conv1d
            if empty:
                return
            self.norm1 = norm(use_norm, norm_groups, chout)
            self.rewrite = klass(chout, 2 * chout, 1, 1, 0)
            self.norm2 = norm(use_norm, norm_groups, 2 * chout)
            self.dconv = DConv(chout, **dconv_kw) if dconv else None

        def forward(self, x, inject=None):
            if not self.freq and x.dim() == 4:
                x = x.view(x.shape[0], -1, x.shape[-1])
            if not self.freq and x.shape[-1] % self.stride:
                x = F.pad(x, (0, self.stride - x.shape[-1] % self.stride))
            y = self.conv(x)
            if self.empty:
                return y
            if inject is not None:
                y = y + (inject[:, :, None] if inject.dim() == 3 and y.dim() == 4 else inject)
            y = F.gelu(self.norm1(y))
            if self.dconv:
                if self.freq:
                    b, c, fr, t = y.shape
                    y = (
                        self.dconv(y.permute(0, 2, 1, 3).reshape(-1, c, t))
                        .view(b, fr, c, t)
                        .permute(0, 2, 1, 3)
                    )
                else:
                    y = self.dconv(y)
            return F.glu(self.norm2(self.rewrite(y)), dim=1)

    class HDecLayer(nn.Module):
        def __init__(
            self,
            chin,
            chout,
            last,
            kernel_size,
            stride,
            norm_groups,
            freq,
            dconv,
            use_norm,
            pad,
            context,
            dconv_kw,
            empty=False,
        ):
            super().__init__()
            self.pad = kernel_size // 4 if pad else 0
            self.last = last
            self.freq = freq
            self.chin = chin
            self.empty = empty
            if freq:
                self.conv_tr = nn.ConvTranspose2d(chin, chout, [kernel_size, 1], [stride, 1])
                klass = nn.Conv2d
            else:
                self.conv_tr = nn.ConvTranspose1d(chin, chout, kernel_size, stride)
                klass = nn.Conv1d
            self.norm2 = norm(use_norm, norm_groups, chout)
            if empty:
                return
            self.rewrite = klass(chin, 2 * chin, 1 + 2 * context, 1, context)
            self.norm1 = norm(use_norm, norm_groups, 2 * chin)
            self.dconv = DConv(chin, **dconv_kw) if dconv else None

        def forward(self, x, skip, length):
            if self.freq and x.dim() == 3:
                x = x.view(x.shape[0], self.chin, -1, x.shape[-1])
            if self.empty:
                y = x
            else:
                y = F.glu(self.norm1(self.rewrite(x + skip)), dim=1)
                if self.dconv:
                    if self.freq:
                        b, c, fr, t = y.shape
                        y = self.dconv(y.permute(0, 2, 1, 3).reshape(-1, c, t)).view(b, fr, c, t)
                        y = y.permute(0, 2, 1, 3)
                    else:
                        y = self.dconv(y)
            z = self.norm2(self.conv_tr(y))
            if self.freq:
                if self.pad:
                    z = z[..., self.pad : -self.pad, :]
            else:
                z = z[..., self.pad : self.pad + length]
            return (z if self.last else F.gelu(z)), y

    class ScaledEmbedding(nn.Module):
        def __init__(self, count, dim, scale):
            super().__init__()
            self.embedding = nn.Embedding(count, dim)
            self.scale = scale

        def forward(self, x):
            return self.embedding(x) * self.scale

    class GroupNormLast(nn.GroupNorm):
        """GroupNorm over (B, T, C)."""

        def forward(self, x):
            return super().forward(x.transpose(1, 2)).transpose(1, 2)

    class SelfLayer(nn.TransformerEncoderLayer):
        """Meta's MyTransformerEncoderLayer, its norm first, a layer scale, a group norm out."""

        def __init__(self, dim, heads, hidden):
            super().__init__(
                dim, heads, hidden, dropout=0.0, activation=F.gelu, batch_first=True, norm_first=True
            )
            self.norm_out = GroupNormLast(1, dim)
            self.gamma_1 = LayerScale(dim, last=True)
            self.gamma_2 = LayerScale(dim, last=True)

        def forward(self, x, src_mask=None, src_key_padding_mask=None, is_causal=False):
            x = x + self.gamma_1(self._sa_block(self.norm1(x), None, None))
            x = x + self.gamma_2(self._ff_block(self.norm2(x)))
            return self.norm_out(x)

    class CrossLayer(nn.Module):
        """Meta's CrossTransformerEncoderLayer, with the same options."""

        def __init__(self, dim, heads, hidden):
            super().__init__()
            self.cross_attn = nn.MultiheadAttention(dim, heads, dropout=0.0, batch_first=True)
            self.linear1 = nn.Linear(dim, hidden)
            self.linear2 = nn.Linear(hidden, dim)
            self.norm1 = nn.LayerNorm(dim)
            self.norm2 = nn.LayerNorm(dim)
            self.norm3 = nn.LayerNorm(dim)
            self.norm_out = GroupNormLast(1, dim)
            self.gamma_1 = LayerScale(dim, last=True)
            self.gamma_2 = LayerScale(dim, last=True)

        def forward(self, q, k):
            key = self.norm2(k)
            x = q + self.gamma_1(self.cross_attn(self.norm1(q), key, key, need_weights=False)[0])
            x = x + self.gamma_2(self.linear2(F.gelu(self.linear1(self.norm3(x)))))
            return self.norm_out(x)

    def sin_embedding(length, dim, max_period):
        pos = torch.arange(length).view(-1, 1, 1)
        half = dim // 2
        phase = pos / (max_period ** (torch.arange(half).view(1, 1, -1) / (half - 1)))
        return torch.cat([torch.cos(phase), torch.sin(phase)], dim=-1)

    def sin_embedding_2d(dim, height, width, max_period):
        pe = torch.zeros(dim, height, width)
        half = dim // 2
        div = torch.exp(torch.arange(0.0, half, 2) * -(math.log(max_period) / half))
        pos_w = torch.arange(0.0, width).unsqueeze(1)
        pos_h = torch.arange(0.0, height).unsqueeze(1)
        pe[0:half:2] = torch.sin(pos_w * div).transpose(0, 1).unsqueeze(1).repeat(1, height, 1)
        pe[1:half:2] = torch.cos(pos_w * div).transpose(0, 1).unsqueeze(1).repeat(1, height, 1)
        pe[half::2] = torch.sin(pos_h * div).transpose(0, 1).unsqueeze(2).repeat(1, 1, width)
        pe[half + 1 :: 2] = torch.cos(pos_h * div).transpose(0, 1).unsqueeze(2).repeat(1, 1, width)
        return pe[None]

    class CrossTransformerEncoder(nn.Module):
        """Self attention on even layers, each branch on the other on odd ones."""

        def __init__(self, dim, heads, layers, hidden, max_period):
            super().__init__()
            self.max_period = max_period
            self.norm_in = nn.LayerNorm(dim)
            self.norm_in_t = nn.LayerNorm(dim)
            self.layers = nn.ModuleList()
            self.layers_t = nn.ModuleList()
            for index in range(layers):
                kind = SelfLayer if index % 2 == 0 else CrossLayer
                self.layers.append(kind(dim, heads, hidden))
                self.layers_t.append(kind(dim, heads, hidden))

        def forward(self, x, xt):
            b, c, fr, t1 = x.shape
            pos = sin_embedding_2d(c, fr, t1, self.max_period).permute(0, 3, 2, 1).reshape(1, t1 * fr, c)
            x = self.norm_in(x.permute(0, 3, 2, 1).reshape(b, t1 * fr, c)) + pos
            xt = xt.transpose(1, 2)
            xt = self.norm_in_t(xt) + sin_embedding(xt.shape[1], c, self.max_period).transpose(0, 1)
            for index, (layer, layer_t) in enumerate(zip(self.layers, self.layers_t, strict=True)):
                if index % 2 == 0:
                    x, xt = layer(x), layer_t(xt)
                else:
                    x, xt = layer(x, xt), layer_t(xt, x)
            return x.reshape(b, t1, fr, c).permute(0, 3, 2, 1), xt.transpose(1, 2)

    class HTDemucs(nn.Module):
        """Meta's HTDemucs for inference, with the options of their published `htdemucs`."""

        UNSUPPORTED = {
            "wiener_iters": 0,
            "end_iters": 0,
            "cac": True,
            "rewrite": True,
            "multi_freqs": None,
            "context_enc": 0,
            "t_emb": "sin",
            "t_norm_in": True,
            "t_norm_in_group": False,
            "t_group_norm": False,
            "t_norm_first": True,
            "t_norm_out": True,
            "t_layer_scale": True,
            "t_gelu": True,
            "t_weight_pos_embed": 1.0,
            "t_sin_random_shift": 0,
            "t_sparse_self_attn": False,
            "t_sparse_cross_attn": False,
            "t_cross_first": False,
            "use_train_segment": True,
            "audio_channels": 2,
        }

        def __init__(
            self,
            sources,
            channels=48,
            channels_time=None,
            growth=2,
            nfft=4096,
            depth=4,
            freq_emb=0.2,
            emb_scale=10,
            kernel_size=8,
            time_stride=2,
            stride=4,
            context=1,
            norm_starts=4,
            norm_groups=4,
            dconv_mode=1,
            dconv_depth=2,
            dconv_comp=8,
            bottom_channels=0,
            t_layers=5,
            t_hidden_scale=4.0,
            t_heads=8,
            t_max_period=10000.0,
            samplerate=44100,
            segment=10,
            **rest,
        ):
            super().__init__()
            for name, value in rest.items():
                # An empty list, zero and False say the same: the option is off.
                if name in self.UNSUPPORTED and (value or None) != (self.UNSUPPORTED[name] or None):
                    raise ValueError(
                        tr(
                            f"HTDemucs : l'option {name}={value!r} n'est pas écrite ici",
                            f"HTDemucs: the option {name}={value!r} is not written here",
                        )
                    )
            self.sources = list(sources)
            self.depth = depth
            self.nfft = nfft
            self.hop_length = nfft // 4
            self.samplerate = samplerate
            self.segment = segment
            self.bottom_channels = bottom_channels
            self.encoder, self.decoder = nn.ModuleList(), nn.ModuleList()
            self.tencoder, self.tdecoder = nn.ModuleList(), nn.ModuleList()
            self.freq_emb = None
            dconv_kw = {"depth": dconv_depth, "compress": dconv_comp}
            chin, chin_z = 2, 4
            chout, chout_z = channels_time or channels, channels
            freqs = nfft // 2
            for index in range(depth):
                use_norm = index >= norm_starts
                freq = freqs > 1
                ker, stri, pad, last_freq = kernel_size, stride, True, False
                if not freq:
                    ker, stri = time_stride * 2, time_stride
                if freq and freqs <= kernel_size:
                    ker, pad, last_freq = freqs, False, True
                if last_freq:
                    chout_z = max(chout, chout_z)
                    chout = chout_z
                common = {"norm_groups": norm_groups, "use_norm": use_norm, "dconv_kw": dconv_kw}
                self.encoder.append(
                    HEncLayer(chin_z, chout_z, ker, stri, freq=freq, dconv=dconv_mode & 1, pad=pad, **common)
                )
                if freq:
                    self.tencoder.append(
                        HEncLayer(
                            chin,
                            chout,
                            kernel_size,
                            stride,
                            freq=False,
                            dconv=dconv_mode & 1,
                            pad=True,
                            empty=last_freq,
                            **common,
                        )
                    )
                if index == 0:
                    chin = 2 * len(self.sources)
                    chin_z = 2 * chin
                self.decoder.insert(
                    0,
                    HDecLayer(
                        chout_z,
                        chin_z,
                        index == 0,
                        ker,
                        stri,
                        freq=freq,
                        dconv=dconv_mode & 2,
                        pad=pad,
                        context=context,
                        **common,
                    ),
                )
                if freq:
                    self.tdecoder.insert(
                        0,
                        HDecLayer(
                            chout,
                            chin,
                            index == 0,
                            kernel_size,
                            stride,
                            freq=False,
                            dconv=dconv_mode & 2,
                            pad=True,
                            context=context,
                            empty=last_freq,
                            **common,
                        ),
                    )
                chin, chin_z = chout, chout_z
                chout, chout_z = int(growth * chout), int(growth * chout_z)
                if freq:
                    freqs = 1 if freqs <= kernel_size else freqs // stride
                if index == 0 and freq_emb:
                    self.freq_emb = ScaledEmbedding(freqs, chin_z, emb_scale)
                    self.freq_emb_scale = freq_emb
            dim = channels * growth ** (depth - 1)
            if bottom_channels:
                self.channel_upsampler = nn.Conv1d(dim, bottom_channels, 1)
                self.channel_downsampler = nn.Conv1d(bottom_channels, dim, 1)
                self.channel_upsampler_t = nn.Conv1d(dim, bottom_channels, 1)
                self.channel_downsampler_t = nn.Conv1d(bottom_channels, dim, 1)
                dim = bottom_channels
            self.crosstransformer = CrossTransformerEncoder(
                dim, t_heads, t_layers, int(dim * t_hidden_scale), t_max_period
            )

        def training_length(self) -> int:
            return int(self.segment * self.samplerate)

        def forward(self, mix):
            length = self.training_length()
            assert mix.shape[-1] == length
            hl = self.hop_length
            frames = math.ceil(length / hl)
            pad = hl // 2 * 3
            z = spectro(pad1d(mix, (pad, pad + frames * hl - length), mode="reflect"), self.nfft, hl)
            z = z[..., :-1, 2 : 2 + frames]
            b, c, fq, t = z.shape
            x = torch.view_as_real(z).permute(0, 1, 4, 2, 3).reshape(b, c * 2, fq, t)
            mean, std = x.mean(dim=(1, 2, 3), keepdim=True), x.std(dim=(1, 2, 3), keepdim=True)
            x = (x - mean) / (1e-5 + std)
            meant, stdt = mix.mean(dim=(1, 2), keepdim=True), mix.std(dim=(1, 2), keepdim=True)
            xt = (mix - meant) / (1e-5 + stdt)

            saved, saved_t, lengths, lengths_t = [], [], [], []
            for index, encode in enumerate(self.encoder):
                lengths.append(x.shape[-1])
                inject = None
                if index < len(self.tencoder):
                    lengths_t.append(xt.shape[-1])
                    tenc = self.tencoder[index]
                    xt = tenc(xt)
                    if tenc.empty:
                        inject = xt
                    else:
                        saved_t.append(xt)
                x = encode(x, inject)
                if index == 0 and self.freq_emb is not None:
                    emb = self.freq_emb(torch.arange(x.shape[-2])).t()[None, :, :, None].expand_as(x)
                    x = x + self.freq_emb_scale * emb
                saved.append(x)
            if self.bottom_channels:
                f = x.shape[2]
                x = self.channel_upsampler(x.flatten(2)).unflatten(2, (f, -1))
                xt = self.channel_upsampler_t(xt)
            x, xt = self.crosstransformer(x, xt)
            if self.bottom_channels:
                x = self.channel_downsampler(x.flatten(2)).unflatten(2, (f, -1))
                xt = self.channel_downsampler_t(xt)

            offset = self.depth - len(self.tdecoder)
            for index, decode in enumerate(self.decoder):
                x, pre = decode(x, saved.pop(-1), lengths.pop(-1))
                if index >= offset:
                    tdec = self.tdecoder[index - offset]
                    if tdec.empty:
                        xt, _ = tdec(pre[:, :, 0], None, lengths_t.pop(-1))
                    else:
                        xt, _ = tdec(xt, saved_t.pop(-1), lengths_t.pop(-1))

            s = len(self.sources)
            x = x.view(b, s, -1, fq, t) * std[:, None] + mean[:, None]
            zout = torch.view_as_complex(x.view(b, s, -1, 2, fq, t).permute(0, 1, 2, 4, 5, 3).contiguous())
            zout = F.pad(F.pad(zout, (0, 0, 0, 1)), (2, 2))
            spectral = ispectro(zout, hl, hl * math.ceil(length / hl) + 2 * pad)[..., pad : pad + length]
            return xt.view(b, s, -1, length) * stdt[:, None] + meant[:, None] + spectral

    return HTDemucs


def network(path: Path):
    """The network of a checkpoint of Meta's, read without running anything from it."""
    import torch

    net_class = _modules()
    # The pickle names Meta's class, its segment a Fraction, and numpy scalars in its training arguments:
    # these types are rebuilt from their values, nothing else is allowed, and nothing of the file is called.
    allowed = [
        (net_class, "demucs.htdemucs.HTDemucs"),
        Fraction,
        (np._core.multiarray.scalar, "numpy.core.multiarray.scalar"),
        np.dtype,
        np.dtypes.Float64DType,
        np.dtypes.Float32DType,
        np.dtypes.Int64DType,
    ]
    with torch.serialization.safe_globals(allowed):
        package = torch.load(path, map_location="cpu", weights_only=True)
    net = net_class(*package["args"], **package["kwargs"])
    net.load_state_dict({name: value.float() for name, value in package["state"].items()})
    return net.eval()


def separate(net, samples: np.ndarray, progress=lambda value: None, overlap: float = OVERLAP) -> dict:
    """The stems of stereo `samples` (2, frames) at 44.1 kHz, by name, as Meta's apply_model gives them."""
    import torch

    mix = torch.from_numpy(np.ascontiguousarray(samples, dtype=np.float32))
    # The model sees a signal of unit spread, whatever the level of the song (Meta's command line).
    reference = mix.mean(0)
    mean, spread = reference.mean(), reference.std() + 1e-8
    mix = (mix - mean) / spread

    channels, length = mix.shape
    segment = net.training_length()
    stride = int((1 - overlap) * segment)
    weight = torch.cat(
        [torch.arange(1, segment // 2 + 1), torch.arange(segment - segment // 2, 0, -1)]
    ).float()
    weight = weight / weight.max()
    out = torch.zeros(len(net.sources), channels, length)
    total = torch.zeros(length)
    offsets = range(0, length, stride)
    with torch.no_grad():
        for done, offset in enumerate(offsets):
            # A window is centred on its part of the song, the song itself around it, zeros past its ends.
            size = min(segment, length - offset)
            start = offset - (segment - size) // 2
            window = torch.nn.functional.pad(
                mix[:, max(0, start) : min(length, start + segment)],
                (max(0, -start), max(0, start + segment - length)),
            )
            part = net(window[None])[0]
            begin = (segment - size) // 2
            out[..., offset : offset + size] += weight[:size] * part[..., begin : begin + size]
            total[offset : offset + size] += weight[:size]
            progress((done + 1) / len(offsets))
    # The mean taken off the mix goes back once, shared by the stems: Meta's command line adds it to each.
    out = out / total * spread + mean / out.shape[0]
    return {name: out[index].numpy() for index, name in enumerate(net.sources)}


@dataclass
class HTDemucsSeparator:
    folder: Path
    told: object = None  # hears the size of the weights before they are downloaded

    def signature(self) -> str:
        return SIGNATURE

    def separate(self, audio: Audio, progress) -> dict[str, Audio]:
        import torch
        import torchaudio

        progress(0.0)
        net = network(weights(self.folder, self.told or (lambda megabytes: None)))
        samples = torch.from_numpy(np.ascontiguousarray(audio.samples, dtype=np.float32))
        channels = samples.shape[0]
        if channels == 1:
            samples = samples.repeat(2, 1)
        elif channels > 2:
            samples = samples[:2]
        if audio.rate != RATE:
            samples = torchaudio.functional.resample(samples, audio.rate, RATE)
        stems = separate(net, samples.numpy(), lambda value: progress(0.99 * value))

        out = {}
        for name in ("vocals", "drums", "bass", "other"):
            back = torch.from_numpy(stems[name])
            if audio.rate != RATE:
                back = torchaudio.functional.resample(back, RATE, audio.rate)
            if channels == 1:
                back = back.mean(dim=0, keepdim=True)
            out[name] = Audio(back.numpy().astype(np.float32), audio.rate)
        progress(1.0)
        return out
