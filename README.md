# neroshop - WORK IN PROGRESS
[![banner](assets/images/appicons/LogoLight250x250.png)](https://github.com/layters/testshop "neroshop logo")


NeroShop is a decentralized peer-to-peer marketplace for trading goods and services with [**Monero**](https://getmonero.org/)


> [!Important]
> The neroshop team operates independently
> and is not affiliated, associated, authorized, endorsed by, or in any way officially connected
> with the Monero project, Monero Core team or any corporation.


## Table of Contents
<!-- - [The history behind neroshop](#about)-->
- [Demo](#demo) <!-- - [Documentation](#documentation)-->
- [Building neroshop](#building-neroshop)
  - [Dependencies](#dependencies)
  - [Compiling neroshop from source](#compiling-neroshop-from-source)
- [Choosing a network](#choosing-a-network)
  - [Using Tor (default)](#using-tor-default)
  - [Using i2p](#using-i2p)
  - [Using Reticulum](#using-reticulum)
- [Escrow (experimental)](#escrow-experimental)
- [Contributing](#contributing) <!-- - [Bug Bounty Program]-->
- [License](#license)
- [Donations](#donations)
- [Resources](#resources)
- [Thanks](#thanks)


## Demo
<details>
<summary>Click to load images</summary>
    
![Wallet_Keys_Generation](https://github.com/layters/testshop/blob/main/assets/images/screenshots/Wallet_Keys_Generation.png)
![Registration](https://github.com/layters/testshop/blob/main/assets/images/screenshots/Registration.png)
![Login](https://github.com/layters/testshop/blob/main/assets/images/screenshots/Login.png)
![CatalogGrid](https://github.com/layters/testshop/blob/main/assets/images/screenshots/CatalogGrid.png)
![ProductPage](https://github.com/layters/testshop/blob/main/assets/images/screenshots/ProductPage.png)
![SettingsDialog_Network](https://github.com/layters/testshop/blob/main/assets/images/screenshots/SettingsDialog_Monero.png)
![SettingsDialog_General](https://github.com/layters/testshop/blob/main/assets/images/screenshots/SettingsDialog_General.png)
![SettingsDialog_Peers](https://github.com/layters/testshop/blob/main/assets/images/screenshots/SettingsDialog_Peers.png)
![HomePage](https://github.com/layters/testshop/blob/main/assets/images/screenshots/HomePage.png)
![HomePage_Recent_Listings](https://github.com/layters/testshop/blob/main/assets/images/screenshots/HomePage_Recent_Listings.png)
![Dashboard](https://github.com/layters/testshop/blob/main/assets/images/screenshots/Dashboard_Overview.png)
![Store_Inventory](https://github.com/layters/testshop/blob/main/assets/images/screenshots/Store_InventoryTab.png)
![Store_Inventory_ProductDialog_Top](https://github.com/layters/testshop/blob/main/assets/images/screenshots/Store_InventoryTab_ProductDialog_Top.png)
![Store_Inventory_ProductDialog_Mid](https://github.com/layters/testshop/blob/main/assets/images/screenshots/Store_InventoryTab_ProductDialog_Mid.png)
![Store_Inventory_ProductDialog_Bottom](https://github.com/layters/testshop/blob/main/assets/images/screenshots/Store_InventoryTab_ProductDialog_Bottom.png)
![WalletPage_Send](https://github.com/layters/testshop/blob/main/assets/images/screenshots/WalletPage_BalanceSend.png)
![WalletPage_Receive](https://github.com/layters/testshop/blob/main/assets/images/screenshots/WalletPage_BalanceReceive.png)
![WalletPage_Transactions](https://github.com/layters/testshop/blob/main/assets/images/screenshots/WalletPage_BalanceTxs.png)
![ProfilePage_ListingsTab](https://github.com/layters/testshop/blob/main/assets/images/screenshots/ProfilePage_ListingsTab.png)
![ProfilePage_RatingsTab](https://github.com/layters/testshop/blob/main/assets/images/screenshots/ProfilePage_RatingsTab.png)
![ProfilePage_With_Custom_Avatar](https://github.com/layters/testshop/blob/main/assets/images/screenshots/ProfilePage_With_Custom_Avatar.png)
![MessagesPage](https://github.com/layters/testshop/blob/main/assets/images/screenshots/Messages_Page.png)

</details>


## Building neroshop

On Linux (glibc 2.35 or newer), look for `neroshop-x86_64.AppImage` or `neroshop-aarch64.AppImage` on the [releases page](https://github.com/layters/testshop/releases).
Run `chmod +x neroshop-$(uname -m).AppImage` and then `./neroshop-$(uname -m).AppImage`.
Without FUSE, use `./neroshop-$(uname -m).AppImage --appimage-extract-and-run`.

### Dependencies
:heavy_check_mark: = Currently in use | :o: = Optional | :x: = Marked for deprecation | :grey_question: = Not in use, but may be considered 

:white_square_button: = For CLI only | :package: = Bundled

|      Library                                                       | Minimum Ver.       |         Purpose                                                        | Status                                             |
|--------------------------------------------------------------------|--------------------|------------------------------------------------------------------------|----------------------------------------------------|
| [monero-cpp](https://github.com/woodser/monero-cpp)                | latest             | monero wallet and payment system                                       | :heavy_check_mark: :package:                       |
| [sqlite3](https://sqlite.org/)                                     | 3.38.0             | database management                                                    | :heavy_check_mark: :package:                       |
| [QR Code generator](https://github.com/nayuki/QR-Code-generator)   | ?                  | qr code generation                                                     | :heavy_check_mark: :package:                       |
| [json](https://github.com/nlohmann/json/)                          | ?                  | json parsing                                                           | :x: :package:                                      |
| [curl](https://github.com/curl/curl)                               | ?                  | currency conversion                                                    | :heavy_check_mark: :white_square_button:           |
| [openssl](https://github.com/openssl/openssl)                      | 1.1.1              | for curl, sha256 sum and message encryption                            | :heavy_check_mark:                                 |
| [Qt](https://www.qt.io/)                                           | 5.15.0             | graphical user interface                                               | :heavy_check_mark:                                 |
| [stduuid](https://github.com/mariusbancila/stduuid)                | ?                  | unique id generation                                                   | :heavy_check_mark: :white_square_button: :package: |
| [linenoise](https://github.com/antirez/linenoise)                  | ?                  | command line interface                                                 | :heavy_check_mark: :white_square_button: :package: |
| [lua](https://www.lua.org/)                                        | 5.1.5              | custom plugins                                                         | :heavy_check_mark: :package:                       |
| [cxxopts](https://github.com/jarro2783/cxxopts)                    | ?                  | command line option parser                                             | :heavy_check_mark: :package:                       |
| [i2pd](https://github.com/PurpleI2P/i2pd)                          | ?                  | anonymous network                                                      | :x: :package:                                      |
| [fmt](https://github.com/fmtlib/fmt)                               | ?                  | log formatting                                                         | :heavy_check_mark: :package:                       |
| [protobuf](https://github.com/protocolbuffers/protobuf)            | ?                  | network data serialization                                             | :heavy_check_mark:                                 |
| [tor](https://www.torproject.org/)                                 | ?                  | anonymous network                                                      | :heavy_check_mark:                                 |
| [subprocess.h](https://github.com/sheredom/subprocess.h)           | ?                  | process management                                                     | :heavy_check_mark: :package:                       |
| [microReticulum](https://github.com/attermann/microReticulum)      | ?                  | anonymous network                                                      | :grey_question: :package:                          |

### Compiling neroshop from source
**0. Install prerequisites**

Debian/Ubuntu
```bash
sudo apt install build-essential cmake git
```
Arch
```bash
sudo pacman -S --needed base-devel cmake git
```
Fedora
```bash
sudo dnf install gcc gcc-c++ make cmake git
```


**1. Clone neroshop (and its submodules)**
```bash
git clone --recurse-submodules https://github.com/layters/testshop.git
```
```bash
cd testshop
```


**2. Install dependencies**

Debian/Ubuntu
```bash
sudo apt update && sudo apt install libcurl4-openssl-dev qtdeclarative5-dev qml-module-qt-labs-platform qml-module-qtquick-controls qml-module-qtquick-controls2 qml-module-qtquick-shapes qml-module-qtquick-dialogs tor pkg-config libssl-dev libzmq3-dev libunbound-dev libsodium-dev libunwind8-dev liblzma-dev libreadline6-dev libexpat1-dev libpgm-dev qttools5-dev-tools libhidapi-dev libusb-1.0-0-dev libprotobuf-dev protobuf-compiler libudev-dev libboost-chrono-dev libboost-date-time-dev libboost-filesystem-dev libboost-locale-dev libboost-program-options-dev libboost-regex-dev libboost-serialization-dev libboost-system-dev libboost-thread-dev python3 ccache
```
Arch
```bash
sudo pacman -Syu --needed curl qt5-declarative qt5-quickcontrols qt5-quickcontrols2 qt5-graphicaleffects tor boost openssl zeromq libpgm unbound libsodium libunwind xz readline expat gtest python3 ccache qt5-tools hidapi libusb protobuf systemd
```
Fedora (missing Qt/QML libraries)
```bash
sudo dnf install libcurl-devel boost-static libstdc++-static pkgconf boost-devel openssl-devel zeromq-devel openpgm-devel unbound-devel libsodium-devel libunwind-devel xz-devel readline-devel expat-devel gtest-devel ccache qt5-linguist hidapi-devel libusbx-devel protobuf-devel protobuf-compiler systemd-devel
```


**3. Install expat and unbound:**
```bash
cd external/monero-cpp/external/monero-project
```

```bash
wget https://github.com/libexpat/libexpat/releases/download/R_2_4_8/expat-2.4.8.tar.bz2
tar -xf expat-2.4.8.tar.bz2
sudo rm expat-2.4.8.tar.bz2
cd expat-2.4.8
./configure --enable-static --disable-shared
make
sudo make install
cd ../
```

```bash
wget https://www.nlnetlabs.nl/downloads/unbound/unbound-1.22.0.tar.gz
tar xzf unbound-1.22.0.tar.gz
sudo apt update
sudo apt install -y build-essential
sudo apt install -y libssl-dev
sudo apt install -y libexpat1-dev
sudo apt-get install -y bison
sudo apt-get install -y flex
cd unbound-1.22.0
./configure --with-libexpat=/usr --with-ssl=/usr --enable-static-exe
make
sudo make install
cd ../
```

<!-- git submodule update --init --force --recursive --> <!-- <= call this before building monero -->
> [!Tip]
> Avoid using the `-j$(nproc)` option if you have <= 4 CPU cores and <= 4GB RAM to prevent system crashes. Use `-j1` instead.

**4. Build monero-project to create .a libraries**
```bash
make release-static -j$(nproc)
```
```bash
cd ../../../../
```


**5. Build neroshop**

To build with [**CMake**](https://cmake.org/):

```bash
# Build external libraries
cd external/
cmake .
make -j$(nproc) # <- This may need to be ran twice to reach 100%
cd ..
```

```bash
# Build neroshop
cd build
cmake .. #-DNEROSHOP_BUILD_CLI=1 #-DNEROSHOP_BUILD_TESTS=1
make -j$(nproc)
```
> Other supported build systems: [`Meson`](https://mesonbuild.com/) (broken - for now)


## Choosing a network

### Using Tor (default)

### Using i2p
1. Download the Java I2P from the [official website](https://geti2p.net/en/download)
```bash
#sudo apt install default-jre # <- Debian/Ubuntu
#sudo pacman -S jre-openjdk   # <- Arch
java -jar i2pinstall_<version>.jar
```
2. After installation, open the terminal and start I2P with the following command: 
```bash
/home/$USER/i2p/i2prouter start
```
3. In your browser, visit http://127.0.0.1:7657/configclients. Scroll down to enable the **SAM application bridge** and then save the configuration.
4. Restart I2P for the changes to take effect:
```bash
/home/$USER/i2p/i2prouter stop
/home/$USER/i2p/i2prouter start
```
5. SAM is now enabled. Please wait a few minutes before starting `neroshopd` with I2P as the network type, followed by `neroshop` in a separate terminal:
```bash
./neroshopd --network=i2p
```
```bash
./neroshop
```

### Using Reticulum
1. First, start `neroshopd` with Reticulum as the network type. Then, in a separate terminal, start `neroshop`:
```bash
./neroshopd --network=reticulum
```
```bash
./neroshop
```


## Escrow (experimental)
Escrow is off by default. **Use test funds only.** Monero multisig is experimental. Funds can get stuck or a participant could steal them.

### Switching it on
1. Go to **Settings → Escrow** and turn on **Escrow (experimental)**. The switch saves automatically.
2. For escrow with an arbiter, enter the **Arbiter ID** and **Fee address**, then choose **Save arbiter**. The buyer, seller and arbiter must all use the same details. The arbiter also needs to turn on escrow and accept each order before the buyer pays.
3. Sign out and sign in again before using the new settings.

The arbiter can copy their primary address from **Wallet** to use as their ID. The fee address can be a standard address or a subaddress on the same Monero network. Integrated addresses aren't supported.

If an older `neroshopd` is still running, quit it. It accepts only one connection. Orders and escrow now use separate background connections.

These settings are stored in `settings.json`. The `escrow_arbiter` entry is optional.

- Linux: `~/.config/neroshop/settings.json`
- macOS: `~/Library/Preferences/neroshop/settings.json`
- Windows: `%LOCALAPPDATA%\neroshop\settings.json`

```json
"experimental_escrow": true,
"escrow_arbiter": { "id": "<user id>", "fee_address": "<Monero address>" }
```

### Payment options
With escrow on, choose a payment option at checkout. Every listing in your cart must accept it. Sellers choose which options to accept when they list a product.

- **Escrow with an arbiter** (*Escrow* on the listing). Choose an arbiter you trust to settle disputes. Any two of the three participants can move the funds (2-of-3).
- **Escrow without an arbiter** (*Multisig* on the listing). Both buyer and seller must sign (2-of-2). If either disappears, refuses or loses their wallet, the funds can stay locked forever. There's no timeout.
- **Pay the seller directly** (*Finalize* on the listing). There's no escrow protection. Wait for the seller’s signed subaddress in **Orders**, even with escrow off. Check with the seller and pay the exact amount once. Never substitute the seller’s profile address. If two addresses arrive for one order, stop and contact the seller.

For a new direct order, the seller’s synced wallet creates a subaddress labelled with the order number and a buyer identifier. The seller’s order card shows incoming transfers to that address, including partial and excess payments. Wait for the full price to be confirmed and unlocked before shipping. Only unlocked funds count as overpayment. Never refund an unconfirmed or locked transfer. Spending the proceeds does not erase the receipt. Check the wallet as well, especially after a disconnect or reorganization.

### Known limits
- Update both clients and the daemon. An old seller won't send a subaddress. A new buyer keeps waiting. An old buyer may still see the seller's primary address. Orders without the signed `subaddress-v1` marker get no new address, even if signed or confirmed as sent. Check the old wallet history with the other party before doing anything. Don't pay again or reopen new orders in an older client.
- The seller checks the buyer’s Monero spend signature on the RSA public key or the whole account record before creating an address. A signature on the account ID alone is insufficient. If the seller can’t verify your key, check that your original account key files are present and sign in again with the daemon online. Login can renew an old ID-only record. Keep the matching private key to read the reply. Publishing a record doesn’t guarantee delivery.

### Direct payment addresses and recovery

Account 0 can have **96 indices beyond the highest confirmed receipt**, starting from index 0. A positive payment on a higher index moves the window, even if partial or still locked. Pool transactions can appear on the card but cannot advance the window. Manual and escrow addresses count too. The seller checks wallet history again each round and pauses new allocations if history is unavailable or a saved address doesn’t match the wallet.

The last 16 places are reserved for buyers without another direct address in that gap. This keeps one buyer from filling the window. Many accounts can still fill it. If full, existing orders keep their addresses. New orders wait for a payment to confirm at a higher index. **Never reuse an address**, even after an order expires. Time passing doesn’t help a wallet find funds during a seed restore.

Monero wallet2 normally looks ahead 50 accounts and 200 subaddresses per account (see the wallet2 constructor and `expand_subaddresses` in `src/wallet/wallet2.cpp`). Two gaps of 96 fit inside 200, leaving room if one recent receipt disappears. Custom lookahead, larger gaps from other uses and chain reorganizations can affect recovery. Restore from before the first payment with sufficient lookahead for all gaps. Use one installation per wallet and back up the wallet files, account keys and databases together. The seed alone cannot restore labels or order mappings.

If the wallet cache is missing, for example after signing in with the seed, the seller’s app rebuilds account 0 up to the highest saved order in `escrow.db`. An address has to match its saved index before it’s added back. If one doesn’t match, new addresses stop and the other orders still show their payments. If both the cache and the database are lost, restore backups before accepting orders. Otherwise the wallet could issue a previous payment address again.

### Using an escrow
Open the order in **Orders** and follow the next step on its card. Expand **Details** to check the fees.

- **Back up the escrow wallet.** Write down its seed and restore height before you view the payment address. Keep them private. Your main wallet seed can't restore this wallet. There's no restore screen yet. Never restore an older wallet file. Signing twice from the same state can expose a key.
- **Send the exact amount once.** Only pay while the card shows the address. If you paid too little, check your wallet first and send only the missing part. Funds sent after settlement can't be recovered.
- **Wait for delivery before releasing funds.** Releases, refunds and rulings can't be undone. Both sides need to come online from time to time. There's no automatic payout. Turning escrow off stops new escrows. You can still finish existing ones.
- A payout can disappear before it has 10 confirmations. Neroshop tries again. If the network still refuses it, the recipient can cancel the attempt and ask the other side to sign a new payout. Without an arbiter, this depends on both sides cooperating.

### Fees and extra payments
- The network fee comes out of the payout or refund. On a fully paid order with an arbiter, the arbiter also gets 0.5% of the **order price**, even on a refund or when there's no dispute. Check **Details** on older orders. Some charge this fee only after a ruling.
- If the buyer paid too little, the only possible payout is a refund. There's no arbiter fee. The deposit still needs to cover the network fee.
- If the unlocked balance exceeds the order price by **0.001 XMR or more** when the payout is prepared, the extra goes back to the buyer with the payout. Smaller amounts stay in escrow for good.
- The payout excludes funds that are still locked when it's prepared or arrive later. Once the order is settled, those funds can't be recovered.
- While **0.001 XMR or more** is still arriving, the buyer can't release the funds. If a refund or a ruling for the buyer would leave that much behind, neroshop asks the buyer to confirm. A ruling for the seller goes ahead without waiting for those funds or asking the buyer.

### Changes that apply even when escrow is off
- Orders are signed by the buyer, and nodes reject an order whose signature does not verify. Orders in the old format are still shown, marked as unsigned.
- The shipping address is encrypted for the seller. Older versions cannot read it, so buyers and sellers should update together.
- Nodes only store an order or a message under the hash of its content.
- An order can only be placed if the seller's public key is found on the network, because the address is never sent unencrypted.
- New accounts sign the public key in their user record, and the newest signed record wins. If only unsigned records exist and their keys differ, no order can be placed with that seller. Accounts from older versions get the signature when they are registered again. That replaces the local keys, so finish open orders first.
- The Orders page lists your purchases and sales.

### Tests
None of these touch stagenet or mainnet. From a fresh clone, with a C++17 compiler, CMake 3.16 or newer and the OpenSSL and SQLite development files (on Debian or Ubuntu: `build-essential cmake libssl-dev libsqlite3-dev`). `external/json` and `external/fmt` are part of the repository, no submodule is needed:

    cmake -S tests/escrow -B build-escrow -D CMAKE_CXX_FLAGS=-O1
    cmake --build build-escrow -j4
    ctest --test-dir build-escrow -j4 --output-on-failure

    cmake -S tests/order_seal -B build-order
    cmake --build build-order
    ctest --test-dir build-order --output-on-failure

On Linux, with `libprotobuf-dev protobuf-compiler` too, the connection between neroshop and neroshopd:

    cmake -S tests/ipc -B build-ipc
    cmake --build build-ipc
    ctest --test-dir build-ipc --output-on-failure

Four more checkout and linking tests are Python scripts that compile what they need (Python 3):

    for t in crypto_link cart_checkout checkout_currency mixed_currency; do python3 tests/order_seal/${t}_test.py || break; done

The tests with real wallets on a private regtest chain need the `external/monero-cpp` submodule and are described in [tests/escrow_wallet](tests/escrow_wallet/README.md).


## Contributing
See [Wiki](https://github.com/layters/testshop/wiki)


## License
This project is licensed under the [GNU General Public License v3.0](LICENSE)


## Donations
**Monero (XMR):**
```
83QbQvnnyo7515rEnW8XwF1hbP5qMab6sHXFzP6pg3EKGscgXCbVjbt1FX5SF7AV9p4Ur1tiommuQSzrQQRHkZicVYu6j8Y
```
<p align="center">
    <a href="monero:83QbQvnnyo7515rEnW8XwF1hbP5qMab6sHXFzP6pg3EKGscgXCbVjbt1FX5SF7AV9p4Ur1tiommuQSzrQQRHkZicVYu6j8Y" target="_blank"><img src="assets/images/donate_xmr.png" width="128" height="128"></img></a>
</p>


## Resources
- Website: [neroshop.org](https://neroshop.org/) (out of service)
- DHT Specification: [specs](https://github.com/layters/specs)
- Git Mirrors: 
    - [Codeberg](https://codeberg.org/layter/neroshop)
    - [GitHub](https://github.com/layters/testshop)
    - [Radicle](https://radicle.xyz): `rad:z2Y72SYpHTkiRXrn4hkZaf1VYhc7J`
- Matrix: [#neroshop:matrix.org](https://matrix.to/#/#neroshop:matrix.org)


## Thanks
* [yuriio147](https://github.com/yuriio147)
* [u/EchoingCat](https://www.reddit.com/user/EchoingCat/)

[//]: # (git checkout -b main)
[//]: # (git add .gitignore .gitmodules assets/ cmake/ CMakeLists.txt external/ LICENSE meson.build meson.options proto/ qml/ qml.qrc README.md src/ tests/)
[//]: # (git commit -m"..."    or    git commit -a --allow-empty-message -m "")
[//]: # (sudo git push -u origin main --force)
[//]: # (git push codeberg main)
[//]: # (adding an external lib to submodules index: git submodule add <url> external/<folder>)
[//]: # (removing an external lib from submodules index: git rm -rf --cached external/<folder>)
