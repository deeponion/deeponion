# Various test vectors

## mainnet_alt.json

DeepOnion: 2016 blocks on the DeepOnion mainnet genesis, at the mainnet PoW limit (nBits
`0x1e01ffff`), 12 seconds apart so the first retarget raises the difficulty by the maximum
factor of 4. The blocks are built as `mining_mainnet.py` builds them (`build_block`): version
`0x20000000`, a coinbase paying the flat PoW reward to the P2PKH script below, with
`nLockTime` 0 and a final sequence. Only the nonces are ground:

```sh
gcc -O3 -o grind_nonce contrib/deeponion/grind_nonce.c -lcrypto -lpthread
contrib/deeponion/gen_mainnet_alt.py ./grind_nonce $(nproc)
```

The payout script `76a914eadbac7f36c37e39361168b7aaee3cb24a25312d88ac` is Bitcoin's original
choice, derived from the first BIP32 test vector master key.
