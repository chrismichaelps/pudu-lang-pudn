/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Targets that need a session of the engine: what it kept on the disk, what
 * others say to it, and calls from other languages.
 */
#ifndef LAB_FUZZ_ENGINE_SESSION_H
#define LAB_FUZZ_ENGINE_SESSION_H

#include <stddef.h>
#include <stdint.h>

void fuzz_calls(const uint8_t *data, size_t len);
void fuzz_directory(const uint8_t *data, size_t len);
void fuzz_edits(const uint8_t *data, size_t len);
void fuzz_kept_channels(const uint8_t *data, size_t len);
void fuzz_kept_drops(const uint8_t *data, size_t len);
void fuzz_kept_objects(const uint8_t *data, size_t len);
void fuzz_notice(const uint8_t *data, size_t len);
void fuzz_requests(const uint8_t *data, size_t len);
void fuzz_replies(const uint8_t *data, size_t len);
void fuzz_talk(const uint8_t *data, size_t len);

#endif
