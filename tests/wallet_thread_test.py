"""Compile production session, manager and wallet methods with offline RPC and Qt doubles."""
from pathlib import Path
from tempfile import TemporaryDirectory
import os
import re
import subprocess

root = Path(__file__).resolve().parents[1]
wallet = root / 'src/core/wallet'
gui = root / 'src/gui'


def section(text, start, end):
    begin = text.index(start)
    return text[begin:text.index(end, begin)]


def header(path):
    return re.sub(r'^#(?:include ["<](?:Q|daemon/|utils/|wallet/|\.\.).*|pragma .*)$', '',
                  path.read_text(), flags=re.M)


def build():
    core = (wallet / 'wallet.cpp').read_text()
    manager = (gui / 'wallet_manager.cpp').read_text()
    user = (root / 'src/core/market/user.cpp').read_text()
    user_header = (root / 'src/core/market/user.hpp').read_text()
    ownership = section(user_header, '    std::shared_ptr<const Wallet> wallet_owner;', 'private:')
    seller = (root / 'src/core/market/seller.cpp').read_text()
    serializer = (root / 'src/core/protocol/p2p/serializer.cpp').read_text()
    # Don't link unrelated virtual methods. Keep the declared session overrides.
    return '\n'.join([
        (root / 'tests/wallet_doubles.hpp').read_text(),
        re.sub(r'virtual (?!~)', '', header(wallet / 'wallet.hpp')),
        header(gui / 'wallet_manager.hpp'),
        header(gui / 'wallet_session.hpp'),
        '#include "src/core/protocol/p2p/signed_text.hpp"',
        '#include "src/core/wallet/monero/signature.hpp"',
        'namespace neroshop {',
        section(core, 'Wallet::Wallet(', '/*std::string Wallet::upload'),
        section(core, 'bool Wallet::verify_password(', 'bool Wallet::change_password('),
        section(core, 'void Wallet::start_transfer(', 'void Wallet::transfer(const std::string& uri)'),
        section(core, 'std::string Wallet::sign_message(', 'void Wallet::set_wallet_type('),
        section(core, 'std::string Wallet::get_primary_address()', 'std::string Wallet::get_address('),
        section(core, 'uint64_t Wallet::get_balance_raw()', 'std::vector<std::string> Wallet::get_transactions('),
        section(core, 'std::string Wallet::get_seed()', 'std::vector<std::string> Wallet::get_seed_languages()'),
        section(core, 'std::vector<std::shared_ptr<monero_transfer>> Wallet::get_transfers(', 'std::string Wallet::make_uri('),
        section(core, 'bool Wallet::daemon_connect_local(', 'void Wallet::daemon_close('),
        section(core, 'neroshop::WalletType Wallet::get_wallet_type()', 'std::string Wallet::get_wallet_network_type_as_string()'),
        section(core, 'monero_wallet_full * Wallet::get_monero_wallet()', 'bool Wallet::file_exists('),
        section(core, 'bool Wallet::is_valid_address(', 'bool Wallet::is_valid_monero_address('),
        (root / 'tests/wallet_market.hpp').read_text(),
        'struct User {', ownership, 'std::string id = "address";',
        'void set_wallet(const Wallet*); Wallet* get_wallet() const; bool has_wallet() const;',
        'bool has_wallet_synced() const; void send_message(const std::string&, const std::string&, const std::string&); };',
        'struct Seller : User { void set_stock_quantity(const std::string&, int); void on_order_received(std::string&); };',
        section(user, 'void User::send_message(', '\n}'), '}',
        section(seller, 'void Seller::set_stock_quantity(', '\n}'), '}',
        section(seller, 'void Seller::on_order_received(', '\n}'), '}',
        section(serializer, 'std::pair<std::string, std::string> Serializer::sign(', '\n}'), '}',
        section(user, 'bool User::has_wallet_synced() const', '\n}'), '}',
        section(user, 'void User::set_wallet(', '\n}'), '}',
        section(user, 'neroshop::Wallet * User::get_wallet() const', '\n}'), '}',
        section(user, 'bool User::has_wallet() const', '\n}'), '}',
        '}', section(manager, 'neroshop::WalletManager::WalletManager(', 'QString neroshop::WalletManager::makeUri('),
        section(manager, 'QString neroshop::WalletManager::getSeed()', 'QStringList neroshop::WalletManager::getSeedLanguages('),
        section(manager, 'QString neroshop::WalletManager::getPrimaryAddress()', 'void neroshop::WalletManager::daemonExecute('),
        section(manager, 'double neroshop::WalletManager::getSyncPercentage()', 'void neroshop::WalletManager::setWalletType('),
        section(manager, 'bool neroshop::WalletManager::isConnectedToDaemon()', 'bool neroshop::WalletManager::fileExists('),
        'using namespace neroshop; int window(QGuiApplication& app, WalletManager* wallet) {',
        '    auto* rootObject = &app.root;',
        section((gui / 'main.cpp').read_text(), '    app.setQuitOnLastWindowClosed(false);',
                '    #endif\n    return 0;'),
        '}',
        (root / 'tests/wallet_scenarios.cpp').read_text()
    ])


if __name__ == '__main__':
    with TemporaryDirectory() as tmp:
        exe = Path(tmp) / 'wallet'
        subprocess.run(['perl', '-e', 'alarm 90; exec @ARGV', '--', 'c++', '-std=c++17', '-pthread',
                        '-I', root, '-I', root / 'external/json/single_include', *os.getenv('CXXFLAGS', '').split(),
                        '-x', 'c++', '-', '-o', exe], input=build(), text=True, check=True)
        subprocess.run(['perl', '-e', 'alarm 25; exec @ARGV', '--', exe], cwd=tmp, check=True, timeout=30)
