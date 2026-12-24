/* SPDX-License-Identifier: GPL-3.0-only */
/* Two equal slots directly below OTA staging. The upper one is the
 * original MONO4K store, readable in place on the first boot. */
#define BANK_AT  0x000A0000u
#define BANK_LEN 0x00040000u
#define SLOT_LEN (BANK_LEN / 2u)
#define SLOT_ORIG (BANK_AT + SLOT_LEN)
