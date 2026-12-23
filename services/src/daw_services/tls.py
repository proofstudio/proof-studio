# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""The TLS context of every download.

Python's `ssl` reads only the root certificates already in Windows' store, and a fresh Windows (a new PC,
Windows Sandbox) fetches a root the first time something asks Windows for it: Parakeet's download from
GitHub failed there with CERTIFICATE_VERIFY_FAILED. `truststore` verifies through Windows' own chain engine,
which fetches the missing root, and also trusts what the machine trusts (a company's proxy).
"""

import ssl

import truststore


def context() -> ssl.SSLContext:
    return truststore.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
