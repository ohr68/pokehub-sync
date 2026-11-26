// A small QR code encoder, for the sign-in link: byte mode, error correction level L, versions 1
// to 5 (up to 106 bytes), which keeps every version's data in a single Reed-Solomon block.
// Written from the QR code standard (ISO/IEC 18004); plain C, so it's also tested on a computer.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define QR_MAX_SIZE 37

typedef struct {
	int size;
	bool dark[QR_MAX_SIZE][QR_MAX_SIZE]; // [row][column]
} QrCode;

// Encodes the text. False when it's longer than 106 bytes.
bool qrEncode(const char* text, QrCode* qr);
