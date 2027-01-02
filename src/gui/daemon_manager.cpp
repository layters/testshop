#include "daemon_manager.hpp"

#include <QCoreApplication>
#include <QFile>

#include <iostream>
#include <chrono>
#include <thread>

#ifdef Q_OS_MACOS
#include <QDebug>
#include <QTimer>
#endif

#include "../neroshop_config.hpp"
#ifdef Q_OS_WIN
#include "../core/tools/device.hpp"
#endif
#include "../core/protocol/transport/client.hpp"

neroshop::DaemonManager::DaemonManager(QObject *parent)
    : QObject{parent}, m_daemonRunning(false), m_daemonConnected(false)//, pid(-1)
{}

neroshop::DaemonManager::~DaemonManager() {
    #ifdef Q_OS_MACOS
    const bool hadSession = m_daemonConnected;
    #endif
    if(m_daemonConnected) {
        disconnect();
    }
    #ifdef Q_OS_MACOS
    // The daemon exits by itself after its last IPC session. Without one there is nothing to wait for.
    if (daemonProcess.state() != QProcess::NotRunning && (!hadSession || !daemonProcess.waitForFinished(5000))) {
        daemonProcess.terminate();
        if (!daemonProcess.waitForFinished(2000)) {
            daemonProcess.kill();
            daemonProcess.waitForFinished(2000);
        }
    }
    #endif
    #ifdef NEROSHOP_DEBUG    
    std::cout << "daemon manager deleted\n";
    #endif
}

qint64 neroshop::DaemonManager::pid(-1);

void neroshop::DaemonManager::startDaemonProcess()
{
    #ifdef Q_OS_MACOS
    if (m_daemonRunning) return;
    const bool ours = !isDaemonRunningAlready();
    if (ours) {
        const QString dir = QCoreApplication::applicationDirPath();
        daemonProcess.setWorkingDirectory(dir);
        daemonProcess.setProcessChannelMode(QProcess::ForwardedChannels);
        daemonProcess.start(dir + "/neroshopd", QStringList{});
        if (!daemonProcess.waitForStarted()) {
            qWarning() << daemonProcess.errorString();
            return;
        }
    }
    setDaemonRunning(true);

    // Retry on the event loop. Closing the window also cancels retries during bootstrap.
    auto *retry = new QTimer(this);
    connect(retry, &QTimer::timeout, this, [this, retry, ours]() {
        if (ours && daemonProcess.state() == QProcess::NotRunning) {
            qWarning() << "neroshopd stopped before the window could connect to it";
            retry->stop();
            setDaemonRunning(false);
            return;
        }
        if (!isDaemonServerBound()) return;
        auto *client = Client::get_main_client();
        if (!client->connect(NEROSHOP_IPC_DEFAULT_PORT, "127.0.0.1")) {
            client->close();
            client->create();
            return;
        }
        retry->stop();
        onConnectionSuccess();
    });
    retry->start(500);
    #else
    // Check if the daemon is already running
    if (m_daemonRunning)
        return;

    #ifdef Q_OS_WIN
    QString program = QCoreApplication::applicationDirPath() + "/neroshopd.exe";
    #else
    QString program;
    if (QFile::exists("neroshopd.AppImage")) {
        program = "./neroshopd.AppImage";
    } else {
        program = "./neroshopd";
    }
    #endif
    QStringList arguments;  // Optional command-line arguments for the daemon

    if(isDaemonRunningAlready()) {
        std::cout << "\033[35m" << program.toStdString() << " was already running in the background\033[0m\n";
        setDaemonRunning(true);
        return;
    }
    
    // Start the daemon process
    daemonProcess.start(program, arguments, QIODevice::ReadWrite);
    if (daemonProcess.waitForStarted()) {
        // Daemon process started successfully
        setDaemonRunning(true);
    } else {
        // Failed to start the daemon process
    }
    #endif
}

void neroshop::DaemonManager::startDaemonProcessDetached() {
    // Check if an internally started daemon is already running (and also connected)
    if (m_daemonRunning)
        return;

    #ifdef Q_OS_WIN
    QString program = QCoreApplication::applicationDirPath() + "/neroshopd.exe";
    #else
    QString program;
    if (QFile::exists("neroshopd.AppImage")) {
        program = "./neroshopd.AppImage";
    } else {
        program = "./neroshopd";
    }
    #endif

    if(isDaemonRunningAlready()) {
        std::cout << "\033[35m" << program.toStdString() << " was already running in the background\033[0m\n";
        setDaemonRunning(true);
        // Connect to daemon server
        std::thread connectionThread([this]() {
            /*// Wait for a certain period before attempting to connect
            std::chrono::seconds delay(10);  // Adjust the duration as needed (e.g., 5 seconds)
            std::this_thread::sleep_until(std::chrono::steady_clock::now() + delay);*/
            while (!isDaemonServerBound()) {
                std::this_thread::sleep_for(std::chrono::seconds(1)); // Adjust the delay as needed
            }

            // Connect to the daemon
            connectToDaemon();
        });
        // Detach the thread, so it runs independently
        connectionThread.detach();
        return;
    }

    // Note: If the calling process exits, the detached process will continue to run unaffected.
    #ifdef Q_OS_WIN
    // Without this flag the daemon gets a console window of its own, and closing that window kills it
    QProcess process;
    process.setProgram(program);
    process.setStandardOutputFile(QProcess::nullDevice());
    process.setStandardErrorFile(QProcess::nullDevice());
    process.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* args) {
        args->flags &= ~CREATE_NEW_CONSOLE;
        args->flags |= CREATE_NO_WINDOW;
    });
    bool success = process.startDetached(&pid);
    #else
    bool success = QProcess::startDetached(program, {}, QString(), &pid);
    #endif
    if(!success) {
        throw std::runtime_error("neroshop daemon process could not be started");
    }
    std::cout << "\033[35;1mneroshopd started (pid: " << pid << ")\033[0m\n";
    setDaemonRunning(true);

    std::thread connectionThread([this]() {
        // Wait for the port to be bound before attempting to connect
        while (!isDaemonServerBound()) {
            std::this_thread::sleep_for(std::chrono::seconds(1)); // Adjust the delay as needed
        }

        // Connect to the daemon
        connectToDaemon();
    });
    // Detach the thread, so it runs independently
    connectionThread.detach();
}

void neroshop::DaemonManager::terminateDaemonProcess() {
    #ifdef Q_OS_WIN
    QString program = "neroshopd.exe";
    #else
    QString program = "neroshopd";
    #endif
    
    // Create a QProcess object
    QProcess process;

    // Set the program to the name or path of the daemon process
    process.setProgram(program);

    // Terminate the process
    process.terminate();
    process.waitForFinished();
}

void neroshop::DaemonManager::connectToDaemon() {
    // Lock the mutex before accessing the client object
    //std::lock_guard<std::mutex> lock(clientMutex);
    
    neroshop::Client * client = neroshop::Client::get_main_client();

    if (!client->connect(NEROSHOP_IPC_DEFAULT_PORT, "127.0.0.1")) {
        onConnectionFailure();
        return;
    }

    onConnectionSuccess(); // setDaemonConnected(true) called here
}

void neroshop::DaemonManager::onConnectionSuccess() {
    std::cout << "\033[32;1mconnected to neroshopd\033[0m\n";
    setDaemonConnected(true);
}

void neroshop::DaemonManager::onConnectionFailure() {
    std::cout << "Failed to connect to neroshopd. Retrying...\n";

    std::this_thread::sleep_until(std::chrono::steady_clock::now() + std::chrono::seconds(5));
    Client* client = Client::get_main_client();
    client->connect(NEROSHOP_IPC_DEFAULT_PORT, "127.0.0.1");
}

void neroshop::DaemonManager::disconnect() {
    Client * client = Client::get_main_client();
    if(client->get_socket() != -1) { // also after the daemon dropped the connection
        client->disconnect();
        setDaemonConnected(false);
        setDaemonRunning(false);
        std::cout << "\033[91;1mdisconnected from neroshopd\033[0m\n";
    }
}

// TODO: don't use isSAMBridgePortBound() when network is set to Tor

double neroshop::DaemonManager::getDaemonProgress() const {
    // Return the progress value (between 0.0 and 1.0) based on the daemon state
    if(m_daemonConnected) return 1.0;
    bool samEnabled = isSAMBridgePortBound();
    if(m_daemonRunning && samEnabled) return 0.5; // Waiting or Launching state
    return 0.0;
}

QString neroshop::DaemonManager::getDaemonStatusText() const {
    // Return the appropriate status text based on the daemon state
    if(m_daemonConnected) return "Connected";
    bool samEnabled = isSAMBridgePortBound();
    if(m_daemonRunning && samEnabled) return "Starting";
    return "Disconnected";
}

void neroshop::DaemonManager::setDaemonRunning(bool running) {
    if (m_daemonRunning != running) {
        m_daemonRunning = running;
        emit daemonRunningChanged(running);
        emit daemonProgressChanged();
        emit daemonStatusTextChanged();
    }
}

void neroshop::DaemonManager::setDaemonConnected(bool connected) {
    if (m_daemonConnected != connected) {
        m_daemonConnected = connected;
        emit daemonConnectedChanged();
        emit daemonProgressChanged();
        emit daemonStatusTextChanged();
    }
}

bool neroshop::DaemonManager::isDaemonRunning() const
{
    return m_daemonRunning;
}

bool neroshop::DaemonManager::isDaemonRunningAlready()
{
    #ifdef Q_OS_WIN
    return device::is_process_running(L"neroshopd.exe");
    #else
    QString program = "neroshopd"; // will work with AppImage as well
    QProcess process;
    process.start("pgrep", QStringList() << program); // specific to Linux-based systems
    process.waitForFinished();

    return process.exitCode() == 0;
    #endif
}

bool neroshop::DaemonManager::isDaemonServerBound() {
    sockets::Handle sockfd = sockets::socket(AF_INET, SOCK_STREAM, 0);
    if (sockfd == -1) {
        std::cerr << "Failed to create socket\n";
        return false;
    }

    struct sockaddr_in serverAddress{};
    serverAddress.sin_family = AF_INET;
    #if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    serverAddress.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    #else
    serverAddress.sin_addr.s_addr = INADDR_ANY;
    #endif
    serverAddress.sin_port = htons(NEROSHOP_IPC_DEFAULT_PORT);

    int result = sockets::bind(sockfd, (struct sockaddr*) &serverAddress, sizeof(serverAddress));
    sockets::close(sockfd);

    return (result == -1); // If bind fails, daemon is already bound to port
}

bool neroshop::DaemonManager::isDaemonConnected() const {
    return m_daemonConnected;
}

bool neroshop::DaemonManager::isDaemonDHTServerBound() {
    sockets::Handle sockfd = sockets::socket(AF_INET, SOCK_DGRAM, 0);
    if (sockfd == -1) {
        std::cerr << "Failed to create socket\n";
        return false;
    }

    struct sockaddr_in serverAddress{};
    serverAddress.sin_family = AF_INET;
    serverAddress.sin_addr.s_addr = INADDR_ANY;
    serverAddress.sin_port = htons(NEROSHOP_P2P_DEFAULT_PORT);

    int result = sockets::bind(sockfd, (struct sockaddr*) &serverAddress, sizeof(serverAddress));
    sockets::close(sockfd);

    return (result == -1);
}

bool neroshop::DaemonManager::isSAMBridgePortBound() {
    constexpr int SAM_BRIDGE_PORT = 7656;  // Default SAM bridge port

    sockets::Handle sockfd = sockets::socket(AF_INET, SOCK_STREAM, 0);
    if (sockfd == -1) {
        std::cerr << "Failed to create socket for SAM bridge port check\n";
        return false; // Assume not bound if socket can't be created
    }

    struct sockaddr_in serverAddress{};
    serverAddress.sin_family = AF_INET;
    serverAddress.sin_addr.s_addr = INADDR_ANY;  // Listen on all interfaces (localhost included)
    serverAddress.sin_port = htons(SAM_BRIDGE_PORT);

    // Try to bind the port
    int result = sockets::bind(sockfd, (struct sockaddr*) &serverAddress, sizeof(serverAddress));
    sockets::close(sockfd);

    // If bind fails (returns -1), port is already bound => SAM bridge likely running
    return (result == -1);
}

