# Escrow wallet tests

These tests drive `MoneroMultisigWallet` (`src/core/wallet/monero/multisig_wallet.hpp`).
They use throw-away wallets on a private `monerod --regtest --offline` chain and never touch
stagenet or mainnet.

These need Linux, the Boost, libsodium and other packages that monero-cpp builds with, `libsqlite3-dev`,
`curl`, and a `monerod` binary from an official Monero release.

    git submodule update --init --recursive external/monero-cpp
    # build monero-cpp as a shared library: external/monero-cpp/build/libmonero-cpp.so,
    # see https://github.com/woodser/monero-cpp#building-monero-cpp
    cmake -S tests/escrow_wallet -B build/escrow_wallet -D CMAKE_BUILD_TYPE=Release
    cmake --build build/escrow_wallet -j4
    export LD_LIBRARY_PATH=$PWD/external/monero-cpp/build
    tests/escrow_wallet/run.sh /path/to/monerod build/escrow_wallet/escrow_wallet_test two_of_two out/two_of_two

    # whole orders: controller, state machine and wallet together, for example release_2of3
    tests/escrow_wallet/run.sh /path/to/monerod build/escrow_wallet/escrow_real_flow_test release_2of3 out/release_2of3

    # the wallet file alone, needs only OpenSSL
    cmake -S tests/escrow_wallet -B build/file_test -D FILE_TEST_ONLY=ON && cmake --build build/file_test
    mkdir -p out/file && build/file_test/multisig_file_test out/file

| Scenario | What has to hold |
| --- | --- |
| `two_of_two` | buyer and seller release the funds, every balance is right to the piconero |
| `two_of_three` | all three pairs of signers: release, refund and ruling, each minus 0.5 % for the arbiter |
| `restarts_2of2`, `restarts_2of3` | every party dies before and after saving each setup round, and during the payout |
| `one_signature_2of2`, `one_signature_2of3` | nobody can send a payout with one signature; of two payouts from the same export only one gets signed, also after a restart |
| `changed_payout` | another address, amount or number of outputs is visible before signing; damaged data and unseen payouts are not signed |
| `two_deposits` | locked deposits do not count, one payout spends both |
| `extra_deposit` | a stranger's deposit does not block the payout and stays in the escrow |
| `short_deposit` | one piconero short: no full payout, but a refund of what is there |
| `old_payout` | a fully signed payout can still be sent after the parties agree on another one |
| `subaddresses` | payouts to subaddresses are exact; integrated addresses are refused up front |
| `dust` | 30 tiny deposits do not block the payout |
| `stale_height` | a new block does not look like a daemon that is not synced |
| `dropped`, `dropped_late` | the node loses a payout right after it was sent, or minutes later: the open wallet notices (takes about 10 minutes) and sends it again |
| `reorg` | the chain changes under the deposit and under the payout: both count once |
| `bad_export` | useless export data is refused and does no lasting harm |
| `send_twice` | a crash between sending and saving: the same payout can be sent again |
| `lost_file` | the backup seed brings back the wallet and it can still sign |
| `bad_setup` | wrong, repeated or missing setup messages are refused and do no lasting harm |
| `wrong_password` | a wrong password or another main wallet leaves the escrow wallet as it was |
| `files` | separate from the user's own wallet, encrypted, owner-only, locked, opt-in |
| `cost` | prints time, memory and file size on a chain of about 1600 blocks |

The scenarios of `escrow_real_flow_test` are listed in the table in `tests/escrow/real_flow_test.cpp`.\n\n`run.sh` also fails if a seed, password, setup message or address appears in the output.
