// SHA-256d nonce scanner for OpenCL devices — midstate variant.
//
// The 80-byte header splits into two SHA-256 blocks:
//   block 0 = bytes  0..63 : version | prev_hash | merkle_root[0..27]
//   block 1 = bytes 64..79 : merkle_root[28..31] | ntime | nbits | nonce
// Block 0 does not contain the nonce, so the host compresses it once per job
// (via OpenSSL) and ships the resulting chaining value as `midstate`. This
// kernel therefore performs two compressions per candidate instead of three.
//
// Optimization notes (TODO for a later iteration):
//   - vectorised lanes (uint4) so one work item hashes several nonces
//   - work-group sized batches with local-memory message scheduling

// No #include: OpenCL C provides uint/uchar/ulong/size_t and rotate()
// natively, and several driver front-ends cannot resolve host headers.

// rotate() operates on the width of its first argument, so the value must
// stay 32-bit: rotate-left by (32 - n) == rotate-right by n (mod 32).
#define SHA256_ROTR(x, n) rotate((uint)(x), (uint)(32u - (n)))

constant uint K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1,
    0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
    0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786,
    0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
    0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
    0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
    0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a,
    0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
    0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

// One SHA-256 compression over a single 64-byte block.
void sha256_block(uint* state, const uchar* block) {
    uint w[64];
    for (int i = 0; i < 16; ++i) {
        w[i] = ((uint)block[i * 4] << 24) | ((uint)block[i * 4 + 1] << 16) |
               ((uint)block[i * 4 + 2] << 8) | ((uint)block[i * 4 + 3]);
    }
    for (int i = 16; i < 64; ++i) {
        uint s0 = SHA256_ROTR(w[i - 15], 7) ^ SHA256_ROTR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint s1 = SHA256_ROTR(w[i - 2], 17) ^ SHA256_ROTR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    uint a = state[0], b = state[1], c = state[2], d = state[3];
    uint e = state[4], f = state[5], g = state[6], h = state[7];

    for (int i = 0; i < 64; ++i) {
        uint S1 = SHA256_ROTR(e, 6) ^ SHA256_ROTR(e, 11) ^ SHA256_ROTR(e, 25);
        uint ch = (e & f) ^ (~e & g);
        uint temp1 = h + S1 + ch + K[i] + w[i];
        uint S0 = SHA256_ROTR(a, 2) ^ SHA256_ROTR(a, 13) ^ SHA256_ROTR(a, 22);
        uint maj = (a & b) ^ (a & c) ^ (b & c);
        uint temp2 = S0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }

    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    state[5] += f;
    state[6] += g;
    state[7] += h;
}

// Returns 1 when hash (big-endian) <= target (big-endian), comparing from the
// most significant byte down.
int meets_target(const uchar* hash, const uchar* target) {
    for (int i = 0; i < 32; ++i) {
        if (hash[i] < target[i]) return 1;
        if (hash[i] > target[i]) return 0;
    }
    return 1;
}

// tail      : 16 bytes = header[64..79]; the nonce occupies tail[12..15].
// midstate  : 32 bytes = 8 big-endian words, SHA-256 state after header[0..63].
// target    : 32 bytes, big-endian.
// found_*   : capacity `max_results` entries.
// counter   : atomic number of results written (may exceed max_results).
__kernel void scan_nonces(__global const uchar* tail,
                          __global const uchar* midstate,
                          __global const uchar* target, __global uint* found_nonces,
                          __global uchar* found_hashes, __global uint* counter,
                          uint base_nonce, uint count, uint max_results) {
    uint gid = get_global_id(0);
    if (gid >= count) return;

    uint nonce = base_nonce + gid;

    // Resume the hash from the host-computed midstate.
    uint st[8];
    for (int i = 0; i < 8; ++i) {
        st[i] = ((uint)midstate[i * 4] << 24) | ((uint)midstate[i * 4 + 1] << 16) |
                ((uint)midstate[i * 4 + 2] << 8) | ((uint)midstate[i * 4 + 3]);
    }

    // Block 1: the 16 tail bytes with the nonce patched in, then the SHA-256
    // padding for a 80-byte (640-bit) message.
    uchar blk[64];
    for (int i = 0; i < 64; ++i) blk[i] = 0;
    for (int i = 0; i < 16; ++i) blk[i] = tail[i];
    blk[12] = (uchar)(nonce);
    blk[13] = (uchar)(nonce >> 8);
    blk[14] = (uchar)(nonce >> 16);
    blk[15] = (uchar)(nonce >> 24);
    blk[16] = 0x80;
    blk[62] = 0x02;  // bit length 640 = 0x280
    blk[63] = 0x80;
    sha256_block(st, blk);  // st now holds SHA-256(header)

    uchar digest[32];
    for (int i = 0; i < 8; ++i) {
        digest[i * 4] = (uchar)(st[i] >> 24);
        digest[i * 4 + 1] = (uchar)(st[i] >> 16);
        digest[i * 4 + 2] = (uchar)(st[i] >> 8);
        digest[i * 4 + 3] = (uchar)(st[i]);
    }

    // Second SHA-256 over the 32-byte digest: exactly one padded block.
    uint st2[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                   0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    uchar blk2[64];
    for (int i = 0; i < 64; ++i) blk2[i] = 0;
    for (int i = 0; i < 32; ++i) blk2[i] = digest[i];
    blk2[32] = 0x80;
    blk2[62] = 0x01;  // bit length 256 = 0x100
    blk2[63] = 0x00;
    sha256_block(st2, blk2);

    uchar hash[32];
    for (int i = 0; i < 8; ++i) {
        hash[i * 4] = (uchar)(st2[i] >> 24);
        hash[i * 4 + 1] = (uchar)(st2[i] >> 16);
        hash[i * 4 + 2] = (uchar)(st2[i] >> 8);
        hash[i * 4 + 3] = (uchar)(st2[i]);
    }

    if (meets_target(hash, target)) {
        uint slot = atomic_inc(counter);
        if (slot < max_results) {
            found_nonces[slot] = nonce;
            for (int i = 0; i < 32; ++i) found_hashes[slot * 32 + i] = hash[i];
        }
    }
}
