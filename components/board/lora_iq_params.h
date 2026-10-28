/*
 * The numbers board_lora_iq.cpp hands lr2021-sdr's library -- private to the
 * board component, in a header so test/host runs the same ones through the
 * library against its chip simulator (test_lora_iq.c). Why each is what it is:
 * the top of board_lora_iq.cpp and its FSK transmit section.
 */
#pragma once

/* Receive session: FIFO reads of this many bytes, one
 * flag check and one sink block per LORA_IQ_CHECK_BYTES, the FIFO level read
 * on one pass in LORA_IQ_LEVEL_EVERY. */
#define LORA_IQ_FIFO_READ   256u
#define LORA_IQ_CHECK_BYTES (4u * LORA_IQ_FIFO_READ)
#define LORA_IQ_LEVEL_EVERY 8u

/* FSK transmit: pairs a second and the phasor's radius. */
#define LORA_FSK_RATE   125000u
#define LORA_FSK_RADIUS 48
