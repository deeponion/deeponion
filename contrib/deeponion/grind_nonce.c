// DeepOnion: grind a block header nonce with all cores (used by gen_mainnet_alt.py).
// Build: gcc -O3 -o grind_nonce grind_nonce.c -lcrypto -lpthread
// Usage: grind_nonce <76-byte header without nonce, hex> <target, hex big-endian> [threads]
#include <openssl/sha.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static unsigned char prefix[76], target[32];
static volatile int found = 0;
static volatile uint32_t result;
static int nthreads;
static void unhex(const char* s, unsigned char* out, int n) { for (int i = 0; i < n; i++) sscanf(s + 2 * i, "%2hhx", &out[i]); }
static void* work(void* arg) {
    uint32_t start = (uint32_t)(uintptr_t)arg;
    unsigned char hdr[80], h1[32], h2[32];
    memcpy(hdr, prefix, 76);
    for (uint64_t n = start; n <= 0xffffffffULL && !found; n += nthreads) {
        uint32_t nonce = (uint32_t)n;
        memcpy(hdr + 76, &nonce, 4);
        SHA256(hdr, 80, h1);
        SHA256(h1, 32, h2);
        // hash is little-endian; compare from the most significant byte
        int cmp = 0;
        for (int i = 31; i >= 0; i--) { if (h2[i] != target[31 - i]) { cmp = h2[i] < target[31 - i] ? -1 : 1; break; } }
        if (cmp <= 0) { result = nonce; found = 1; }
    }
    return NULL;
}
int main(int argc, char** argv) {
    unhex(argv[1], prefix, 76);
    unhex(argv[2], target, 32);
    nthreads = argc > 3 ? atoi(argv[3]) : 4;
    if (nthreads < 1 || nthreads > 64) nthreads = 4;
    pthread_t t[64];
    for (int i = 0; i < nthreads; i++) pthread_create(&t[i], NULL, work, (void*)(uintptr_t)i);
    for (int i = 0; i < nthreads; i++) pthread_join(t[i], NULL);
    if (!found) return 1;
    printf("%u\n", result);
    return 0;
}
