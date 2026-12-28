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
