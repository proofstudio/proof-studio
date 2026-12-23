# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""AMT to ONNX int8, once, in a throwaway environment.

    python tools/amt_export.py <hf folder> <out folder> [--check] [--float]

<hf folder> holds config.json and pytorch_model.bin of stanford-crfm/
music-small-800k or music-medium-800k, or model.safetensors of music-large-800k
(Apache-2.0), downloaded outside the repository. <out folder> receives decoder.onnx (int8) and meta.json: what
daw_services.notes.amt reads with ONNX Runtime and numpy alone. --float keeps
the float weights (decoder.onnx and decoder.onnx.data beside it), for a
graphics card and music-large-800k (run on large).

Needs torch, onnx and onnxruntime (and transformers for --check), none of
which the service needs. The GPT-2 of AMT is written again here rather than
exported from transformers: its cache of keys and values becomes two plain
tensors, [layers, 1, heads, past, head size], one step per token; --check
compares its logits with transformers' on the same tokens, then the int8
model's with the float one's.
"""

from __future__ import annotations

import hashlib
import json
import math
import sys
from pathlib import Path

import numpy as np
import torch
from torch import nn


class Gpt2(nn.Module):
    """GPT-2 as AMT trains it (scale_attn_by_inverse_layer_idx, gelu_new, tied embeddings), with an
    explicit cache. Returns the last position's logits and the cache with the new tokens."""

    def __init__(self, config: dict, weights: dict[str, torch.Tensor]) -> None:
        super().__init__()
        self.layers = config["n_layer"]
        self.heads = config["n_head"]
        self.size = config["n_embd"] // self.heads
        self.epsilon = config["layer_norm_epsilon"]
        self.by_layer = config.get("scale_attn_by_inverse_layer_idx", False)
        # The causal masks, rebuilt in forward; not c_attn.bias, which ends the same way.
        skipped = (".attn.bias", ".attn.masked_bias")
        self.w = nn.ParameterDict(
            {
                k.replace("transformer.", "").replace(".", "_"): nn.Parameter(v.float(), requires_grad=False)
                for k, v in weights.items()
                # lm_head is tied to wte; token_out_embeddings is saved empty (None) by AMT's trainer
                if v is not None and not k.endswith(skipped) and k != "lm_head.weight"
            }
        )

    def norm(self, x, name):
        # The width as a plain int: a shape read from x is a traced list ONNX's layer norm refuses.
        return nn.functional.layer_norm(
            x, (self.heads * self.size,), self.w[f"{name}_weight"], self.w[f"{name}_bias"], self.epsilon
        )

    def forward(self, input_ids, past_key, past_value):
        past = past_key.shape[3]
        steps = input_ids.shape[1]
        positions = torch.arange(steps, dtype=torch.int64) + past
        x = self.w["wte_weight"][input_ids] + self.w["wpe_weight"][positions].unsqueeze(0)
        keys, values = [], []
        # A query at past + j sees the keys up to past + j.
        visible = torch.arange(past + steps).unsqueeze(0) <= (positions.unsqueeze(1))
        for i in range(self.layers):
            h = self.norm(x, f"h_{i}_ln_1")
            qkv = h @ self.w[f"h_{i}_attn_c_attn_weight"] + self.w[f"h_{i}_attn_c_attn_bias"]
            q, k, v = qkv.split(self.heads * self.size, dim=-1)
            q, k, v = (t.view(1, steps, self.heads, self.size).transpose(1, 2) for t in (q, k, v))
            k = torch.cat([past_key[i], k], dim=2)
            v = torch.cat([past_value[i], v], dim=2)
            keys.append(k)
            values.append(v)
            scores = q @ k.transpose(-1, -2) / math.sqrt(self.size)
            if self.by_layer:
                scores = scores / float(i + 1)
            scores = scores.masked_fill(~visible, torch.finfo(scores.dtype).min)
            attended = (scores.softmax(dim=-1) @ v).transpose(1, 2).reshape(1, steps, self.heads * self.size)
            x = x + attended @ self.w[f"h_{i}_attn_c_proj_weight"] + self.w[f"h_{i}_attn_c_proj_bias"]
            h = self.norm(x, f"h_{i}_ln_2")
            h = h @ self.w[f"h_{i}_mlp_c_fc_weight"] + self.w[f"h_{i}_mlp_c_fc_bias"]
            h = 0.5 * h * (1.0 + torch.tanh(math.sqrt(2.0 / math.pi) * (h + 0.044715 * h.pow(3))))
            x = x + h @ self.w[f"h_{i}_mlp_c_proj_weight"] + self.w[f"h_{i}_mlp_c_proj_bias"]
        x = self.norm(x[:, -1, :], "ln_f")
        return x @ self.w["wte_weight"].T, torch.stack(keys), torch.stack(values)


def fold(config: dict, weights: dict[str, torch.Tensor]) -> tuple[dict, dict[str, torch.Tensor]]:
    """AMT's scale by layer folded into its weights: each layer's query part of c_attn, its weight
    and its bias, divided by the layer's rank plus one, and the flag off. The scores stay the same, and
    transformers' fused (SDPA) attention, which ignores the flag, then computes the function AMT learnt."""
    if not config.get("scale_attn_by_inverse_layer_idx", False):
        return config, weights
    prefix = "transformer." if "transformer.wte.weight" in weights else ""
    width, out = config["n_embd"], dict(weights)
    for i in range(config["n_layer"]):
        for part in ("weight", "bias"):
            name = f"{prefix}h.{i}.attn.c_attn.{part}"
            folded = weights[name].clone()
            folded[..., :width] /= i + 1  # Conv1D: [in, query | key | value]
            out[name] = folded
    return config | {"scale_attn_by_inverse_layer_idx": False}, out


def empty_cache(model: Gpt2, past: int = 0) -> tuple[torch.Tensor, torch.Tensor]:
    shape = (model.layers, 1, model.heads, past, model.size)
    return torch.zeros(shape), torch.zeros(shape)


def check_against_transformers(folder: Path, model: Gpt2) -> None:
    from transformers import GPT2LMHeadModel

    # Eager: transformers' SDPA attention drops scale_attn_by_inverse_layer_idx, with which AMT
    # was trained (transformers 4.25), and gives other logits (a gap of 12, seen).
    reference = GPT2LMHeadModel.from_pretrained(folder, attn_implementation="eager").eval()
    tokens = torch.tensor([[55026, 0, 10010, 11000 + 60, 50, 10020, 11000 + 64, 100, 10010, 11000 + 67]])
    with torch.no_grad():
        expected = reference(tokens).logits[0, -1]
        whole, _, _ = model(tokens, *empty_cache(model))
        # The same tokens in two steps: the cache must give the same last logits.
        _, keys, values = model(tokens[:, :7], *empty_cache(model))
        stepped, _, _ = model(tokens[:, 7:], keys, values)
    gap = max((whole[0] - expected).abs().max().item(), (stepped[0] - expected).abs().max().item())
    print(f"écart à transformers : {gap:.2e}")
    if gap > 1e-3:
        raise SystemExit("le GPT-2 réécrit ne rend pas les logits de transformers")


def size_of(layers: int) -> str:
    """Which of stanford-crfm's three models has that many layers; large's 36 are GPT-2 large's, not read from
    its config (the remote export prints meta.json)."""
    return {12: "small", 24: "medium"}.get(layers, "large")


def weights_of(source: Path) -> tuple[Path, dict[str, torch.Tensor]]:
    """The weights file and its tensors: small and medium ship pytorch_model.bin, large model.safetensors
    alone (its keys without "transformer.", no lm_head: Gpt2 takes both forms)."""
    pickled = source / "pytorch_model.bin"
    if pickled.is_file():
        return pickled, torch.load(pickled, map_location="cpu", weights_only=True)
    from safetensors.torch import load_file

    return source / "model.safetensors", load_file(source / "model.safetensors")


def main(argv: list[str]) -> int:
    flags = set(argv[3:])
    if len(argv) < 3 or flags - {"--check", "--float"}:
        print(__doc__)
        return 2
    source, out = Path(argv[1]), Path(argv[2])
    check, keep_float = "--check" in flags, "--float" in flags
    config = json.loads((source / "config.json").read_text(encoding="utf-8"))
    weights_file, weights = weights_of(source)
    model = Gpt2(config, weights).eval()
    if check:
        check_against_transformers(source, model)

    out.mkdir(parents=True, exist_ok=True)
    # --float: over 2 GB (music-large) the exporter writes a file per tensor beside the model: in a folder
    # of their own, gathered below.
    scratch = out / "f32"
    if keep_float:
        scratch.mkdir(exist_ok=True)
    floating = (scratch if keep_float else out) / "decoder-f32.onnx"
    tokens = torch.tensor([[55027, 0, 10010]])
    with torch.no_grad():
        torch.onnx.export(
            model,
            (tokens, *empty_cache(model, 2)),
            str(floating),  # a plain path: over 2 GB the exporter writes the weights beside it only then
            input_names=["input_ids", "past_key", "past_value"],
            output_names=["logits", "present_key", "present_value"],
            dynamic_axes={
                "input_ids": {1: "steps"},
                "past_key": {3: "past"},
                "past_value": {3: "past"},
                "present_key": {3: "total"},
                "present_value": {3: "total"},
            },
            opset_version=17,
            dynamo=False,
        )

    quantized = out / "decoder.onnx"  # what notes.amt reads: int8, or the float model with --float
    if keep_float:
        import shutil

        import onnx

        onnx.save(
            onnx.load(str(floating)),
            str(quantized),
            save_as_external_data=True,
            all_tensors_to_one_file=True,
            location="decoder.onnx.data",
        )
        shutil.rmtree(scratch)
        floating = quantized
    else:
        from onnxruntime.quantization import QuantType, quantize_dynamic

        quantize_dynamic(floating, quantized, weight_type=QuantType.QInt8)

    import onnxruntime

    probe = np.array(
        [[55027, 0, 10010, 11000 + 80 * 128 + 69, 25, 10025, 11000 + 80 * 128 + 72]], dtype=np.int64
    )
    past = np.zeros((model.layers, 1, model.heads, 0, model.size), dtype=np.float32)
    logits = {}
    for name in {floating, quantized}:
        session = onnxruntime.InferenceSession(str(name), providers=["CPUExecutionProvider"])
        logits[name] = session.run(None, {"input_ids": probe, "past_key": past, "past_value": past})[0][0]
    with torch.no_grad():
        expected = model(torch.from_numpy(probe), *empty_cache(model))[0][0].numpy()
    gap = np.abs(logits[floating] - expected).max()
    print(f"écart ONNX float à torch : {gap:.2e}")
    if keep_float:
        if gap > 1e-3:  # the only proof of a float export: it is the model that is read
            raise SystemExit("le modèle float exporté ne rend pas les logits de torch")
    else:
        top = set(np.argsort(expected)[-10:])
        agree = len(top & set(np.argsort(logits[quantized])[-10:]))
        print(f"int8 : {agree} des 10 premiers jetons de torch dans ses 10 premiers")
        floating.unlink()

    with weights_file.open("rb") as handle:  # 3 GB for large: never read whole
        digest = hashlib.file_digest(handle, "sha256").hexdigest()
    meta = {
        "model": source.name,
        "layers": model.layers,
        "heads": model.heads,
        "headSize": model.size,
        "vocab": model.w["wte_weight"].shape[0],  # read from the weights: ours are more than AMT's
        "positions": config["n_positions"],
        "weights": "stanford-crfm/music-" + size_of(model.layers) + "-800k",
        "weightsSha256": digest,
        "licence": "Apache-2.0",
        "quantization": "none, float32"
        if keep_float
        else "int8, dynamic (onnxruntime.quantization.quantize_dynamic, QInt8)",
    }
    trained = source / "affinage.json"  # tuned weights: their base, stages and mixture
    if trained.is_file():
        meta["affinage"] = json.loads(trained.read_text(encoding="utf-8"))
    (out / "meta.json").write_text(json.dumps(meta, indent=1) + "\n", encoding="utf-8", newline="")
    print(f"écrit : {quantized} ({quantized.stat().st_size / 1e6:.0f} Mo)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
