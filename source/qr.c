#include "qr.h"

#include <string.h>

#define MAX_VERSION 5

// Level L, versions 1 to 5: codewords for data and for error correction, all in one block.
static const int DATA_CODEWORDS[MAX_VERSION + 1] = { 0, 19, 34, 55, 80, 108 };
static const int ECC_CODEWORDS[MAX_VERSION + 1] = { 0, 7, 10, 15, 20, 26 };

// The format bits for level L (01) are 1 in the standard's numbering.
#define LEVEL_L_BITS 1
// Mask 0: a module is flipped when its row plus its column is even.
#define MASK 0

typedef struct {
	QrCode* qr;
	bool function[QR_MAX_SIZE][QR_MAX_SIZE];
} Builder;

static void setFunction(Builder* b, int x, int y, bool dark) {
	b->qr->dark[y][x] = dark;
	b->function[y][x] = true;
}

// ---- Reed-Solomon over GF(256), polynomial 0x11D -------------------------------------------

static uint8_t multiply(uint8_t x, uint8_t y) {
	int product = 0;
	for (int i = 7; i >= 0; i--) {
		product = (product << 1) ^ ((product >> 7) * 0x11D);
		product ^= ((y >> i) & 1) * x;
	}
	return (uint8_t)product;
}

// The error correction codewords for the data: the remainder of dividing it by the generator
// polynomial of the given degree.
static void reedSolomon(const uint8_t* data, int length, int degree, uint8_t* out) {
	uint8_t generator[32] = { 0 };
	generator[degree - 1] = 1;
	uint8_t root = 1;
	for (int i = 0; i < degree; i++) {
		for (int j = 0; j < degree; j++) {
			generator[j] = multiply(generator[j], root);
			if (j + 1 < degree) generator[j] ^= generator[j + 1];
		}
		root = multiply(root, 0x02);
	}

	memset(out, 0, degree);
	for (int i = 0; i < length; i++) {
		uint8_t factor = data[i] ^ out[0];
		memmove(out, out + 1, degree - 1);
		out[degree - 1] = 0;
		for (int j = 0; j < degree; j++) out[j] ^= multiply(generator[j], factor);
	}
}

// ---- Fixed patterns ------------------------------------------------------------------------

// A finder (the large squares in three corners) with its white border, centred on (x, y).
static void drawFinder(Builder* b, int x, int y) {
	for (int dy = -4; dy <= 4; dy++) {
		for (int dx = -4; dx <= 4; dx++) {
			int distance = dx * dx > dy * dy ? (dx < 0 ? -dx : dx) : (dy < 0 ? -dy : dy);
			int xx = x + dx, yy = y + dy;
			if (xx >= 0 && xx < b->qr->size && yy >= 0 && yy < b->qr->size) {
				setFunction(b, xx, yy, distance != 2 && distance != 4);
			}
		}
	}
}

static void drawAlignment(Builder* b, int x, int y) {
	for (int dy = -2; dy <= 2; dy++) {
		for (int dx = -2; dx <= 2; dx++) {
			int distance = dx * dx > dy * dy ? (dx < 0 ? -dx : dx) : (dy < 0 ? -dy : dy);
			setFunction(b, x + dx, y + dy, distance != 1);
		}
	}
}

// The level and mask, twice over: beside the top-left finder, and split between the other two.
static void drawFormat(Builder* b, int mask) {
	int data = LEVEL_L_BITS << 3 | mask;
	int remainder = data;
	for (int i = 0; i < 10; i++) remainder = (remainder << 1) ^ ((remainder >> 9) * 0x537);
	int bits = ((data << 10) | remainder) ^ 0x5412;
	int size = b->qr->size;
#define BIT(i) (((bits >> (i)) & 1) != 0)

	for (int i = 0; i <= 5; i++) setFunction(b, 8, i, BIT(i));
	setFunction(b, 8, 7, BIT(6));
	setFunction(b, 8, 8, BIT(7));
	setFunction(b, 7, 8, BIT(8));
	for (int i = 9; i < 15; i++) setFunction(b, 14 - i, 8, BIT(i));

	for (int i = 0; i < 8; i++) setFunction(b, size - 1 - i, 8, BIT(i));
	for (int i = 8; i < 15; i++) setFunction(b, 8, size - 15 + i, BIT(i));
	// Always dark.
	setFunction(b, 8, size - 8, true);
#undef BIT
}

// ---- Encoding ------------------------------------------------------------------------------

typedef struct {
	uint8_t bytes[128];
	int bits;
} BitBuffer;

static void append(BitBuffer* buffer, int value, int count) {
	for (int i = count - 1; i >= 0; i--, buffer->bits++) {
		if ((value >> i) & 1) buffer->bytes[buffer->bits >> 3] |= 0x80 >> (buffer->bits & 7);
	}
}

bool qrEncode(const char* text, QrCode* qr) {
	int length = (int)strlen(text);

	// The smallest version that holds the mode (4 bits), the length (8 bits) and the bytes.
	int version = 1;
	while (version <= MAX_VERSION && 4 + 8 + length * 8 > DATA_CODEWORDS[version] * 8) version++;
	if (version > MAX_VERSION) return false;

	int dataCodewords = DATA_CODEWORDS[version];
	int capacity = dataCodewords * 8;

	BitBuffer buffer;
	memset(&buffer, 0, sizeof(buffer));
	append(&buffer, 0x4, 4); // byte mode
	append(&buffer, length, 8);
	for (int i = 0; i < length; i++) append(&buffer, (uint8_t)text[i], 8);
	// Up to four zeros to end, zeros to the next byte, then the standard's padding bytes.
	append(&buffer, 0, capacity - buffer.bits < 4 ? capacity - buffer.bits : 4);
	append(&buffer, 0, (8 - buffer.bits % 8) % 8);
	for (int pad = 0xEC; buffer.bits < capacity; pad ^= 0xEC ^ 0x11) append(&buffer, pad, 8);

	uint8_t codewords[160];
	int eccCodewords = ECC_CODEWORDS[version];
	memcpy(codewords, buffer.bytes, dataCodewords);
	reedSolomon(codewords, dataCodewords, eccCodewords, codewords + dataCodewords);
	int total = dataCodewords + eccCodewords;

	memset(qr, 0, sizeof(*qr));
	qr->size = 17 + 4 * version;
	Builder b = { .qr = qr };
	memset(b.function, 0, sizeof(b.function));
	int size = qr->size;

	for (int i = 0; i < size; i++) {
		setFunction(&b, 6, i, i % 2 == 0);
		setFunction(&b, i, 6, i % 2 == 0);
	}
	drawFinder(&b, 3, 3);
	drawFinder(&b, size - 4, 3);
	drawFinder(&b, 3, size - 4);
	// Versions 2 to 6 have one alignment pattern, near the bottom-right corner.
	if (version >= 2) drawAlignment(&b, size - 7, size - 7);
	drawFormat(&b, MASK);

	// The codewords go in two-module columns, zigzagging up and down from the bottom right,
	// skipping the vertical timing pattern.
	int bit = 0;
	for (int right = size - 1; right >= 1; right -= 2) {
		if (right == 6) right = 5;
		for (int vertical = 0; vertical < size; vertical++) {
			for (int j = 0; j < 2; j++) {
				int x = right - j;
				bool upward = ((right + 1) & 2) == 0;
				int y = upward ? size - 1 - vertical : vertical;
				if (b.function[y][x] || bit >= total * 8) continue;

				qr->dark[y][x] = ((codewords[bit >> 3] >> (7 - (bit & 7))) & 1) != 0;
				bit++;
			}
		}
	}

	for (int y = 0; y < size; y++) {
		for (int x = 0; x < size; x++) {
			if (!b.function[y][x] && (x + y) % 2 == 0) qr->dark[y][x] = !qr->dark[y][x];
		}
	}

	return true;
}
