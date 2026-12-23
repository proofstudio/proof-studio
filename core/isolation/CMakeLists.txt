# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

# daw_isolation — what Proof Studio and a plugin's host process share:
# the block's memory and the control messages. INTERFACE, like daw_engine: its
# sources compile inside each binary that uses it, beside that binary's JUCE.

add_library(daw_isolation INTERFACE)
add_library(daw::isolation ALIAS daw_isolation)

target_sources(daw_isolation INTERFACE src/SharedBlock.cpp)
target_include_directories(daw_isolation INTERFACE include)
