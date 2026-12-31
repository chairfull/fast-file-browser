#include "photon_internal.h"
#include <execinfo.h>
#include <csignal>
#include <fcntl.h>

// Segfaults must say where: backtrace to stderr + crash.log,
// then re-raise so the exit status stays honest.
static void crashHandler(int sig) {
    void *frames[64];
    int n = backtrace(frames, 64);
    const char *hdr = "\n[crash] signal, backtrace:\n";
    (void)!write(STDERR_FILENO, hdr, strlen(hdr));
    backtrace_symbols_fd(frames, n, STDERR_FILENO);
    const char *home = getenv("HOME");
    if (home) {
        char path[1024];
        snprintf(path, sizeof(path),
                 "%s/.local/share/photon/crash.log", home);
        int fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (fd >= 0) {
            (void)!write(fd, hdr, strlen(hdr));
            backtrace_symbols_fd(frames, n, fd);
            close(fd);
        }
    }
    signal(sig, SIG_DFL);
    raise(sig);
}
static void installCrashHandler() {
    // Fresh install: crash.log's dir may not exist yet, and the
    // handler cannot mkdir safely. Create it now.
    if (const char *home = getenv("HOME")) {
        char dir[1024];
        snprintf(dir, sizeof(dir), "%s/.local/share/photon", home);
        QDir().mkpath(QString::fromLocal8Bit(dir));
    }
    struct sigaction sa{};
    sa.sa_handler = crashHandler;
    sigemptyset(&sa.sa_mask);
    for (int sig : {SIGSEGV, SIGABRT, SIGBUS, SIGFPE})
        sigaction(sig, &sa, nullptr);
}

int runPackLockChild(int argc, char **argv, int i) {
    if (i + 1 >= argc) return 2;
    int fd = ::open(argv[i + 1], O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) return 3;
    int operation = (i + 2 < argc && std::strcmp(argv[i + 2], "shared") == 0)
                        ? LOCK_SH : LOCK_EX;
    while (::flock(fd, operation) != 0) {
        if (errno == EINTR) continue;
        ::close(fd);
        return 4;
    }
    const char ready[] = "LOCKED\n";
    if (::write(STDOUT_FILENO, ready, sizeof(ready) - 1) != ssize_t(sizeof(ready) - 1)) {
        ::close(fd);
        return 5;
    }
    char c = 0;
    while (::read(STDIN_FILENO, &c, 1) == 1 && c != '\n') {}
    ::flock(fd, LOCK_UN);
    ::close(fd);
    return 0;
}
// Bench modes must self-exit even if ctor/pump/destructors wedge
// (closeEvent _Exits for the same reason; return-from-main does not).
void benchWatchdog(int secs, const char *what) {
    int env = qEnvironmentVariableIntValue("PHOTON_BENCH_TIMEOUT_S");
    if (env > 0) secs = env;
    std::thread([secs, what] {
        std::this_thread::sleep_for(std::chrono::seconds(secs));
        fprintf(stderr, "[bench] TIMEOUT %ds in %s, pending=%d\n", secs,
                what, g_thumbPending.load());
        fflush(stderr); fflush(stdout);
        std::_Exit(124);
    }).detach();
}
int main(int argc, char **argv) {
    installCrashHandler();
    g_bootClock.start();
    for (int i = 1; i < argc; ++i) // --verbose == PHOTON_DEBUG=1
        if (std::strcmp(argv[i], "--verbose") == 0)
            qputenv("PHOTON_DEBUG", "1");
    mallopt(M_ARENA_MAX, 2); // many pools: cap glibc arena retention
    mallopt(M_MMAP_THRESHOLD, 64 * 1024); // big decodes return to OS
    mallopt(M_TRIM_THRESHOLD, 64 * 1024);
    for (int i = 1; i < argc; ++i)
        if (std::strcmp(argv[i], "--test-pack-lock-child") == 0)
            return runPackLockChild(argc, argv, i);
    PhotonApp app(argc, argv);
    {
        QString base = QApplication::style()->objectName();
        QApplication::setStyle(base.isEmpty() ? new PhotonStyle
                                              : new PhotonStyle(base));
    }
    dbgBoot("app created");
    QCoreApplication::setOrganizationName("photon");
    QCoreApplication::setApplicationName("photon");
    // libmpv requires C numeric locale; QApplication resets locale from the
    // environment in its constructor, so this must come after it.
    std::setlocale(LC_NUMERIC, "C");
    QApplication::setApplicationName("photon");
    QStringList args = app.arguments();
    QString startDir = QDir::homePath();
    for (int i = 1; i < args.size(); ++i)
        if (!args[i].startsWith('-') && QFileInfo(args[i]).isDir()) startDir = QDir::cleanPath(args[i]);

    if (args.contains("--test-face-sort")) return runFaceSortTest(args);
#ifdef PHOTON_TESTS
    if (args.contains("--test-transfer")) return runTransferTests();
#endif
    { int r = runBenchModes(args); if (r >= 0) return r; }

    MainWindow win(startDir);
    win.show();
    if (args.contains("--hover-shot")) {
        qputenv("PHOTON_HOVER_SHOT", "1");
        int i = args.indexOf("--hover-shot");
        QString file = QFileInfo(args.value(i + 1)).absoluteFilePath();
        QString out = args.value(i + 2);
        QTimer::singleShot(1600, &win, [&win, file] {
            QCursor::setPos(60, 60); fprintf(stderr, "hovering %s\n", qPrintable(file));
            win.hoverFile(file);
            fprintf(stderr, "hover shown\n");
        });
        QTimer::singleShot(3500, &app, [&win, out] {
            QPixmap pm = win.grab();
            pm.save(out);
            printf("hover shot saved: %s\n", qPrintable(out));
            QApplication::quit();
        });
    }
    if (args.contains("--focus-shot")) {
        int i = args.indexOf("--focus-shot");
        QString file = QFileInfo(args.value(i + 1)).absoluteFilePath();
        QString out = args.value(i + 2);
        QElapsedTimer ft;
        QTimer::singleShot(1200, &win, [&win, file, &ft] {
            ft.start(); win.focusFile(file);
            fprintf(stderr, "focus opened\n");
        });
        QTimer::singleShot(2000, &app, [&win, out, &ft] {
            win.grab().save(out);
            printf("focus shot saved: %s at %lld ms\n", qPrintable(out),
                   (long long)ft.elapsed());
            // PgDn then second shot
            QKeyEvent pg(QEvent::KeyPress, Qt::Key_PageDown, Qt::NoModifier);
            QApplication::sendEvent(win.focusOverlay(), &pg);
        });
        QTimer::singleShot(2800, &app, [&win, out] {
            win.grab().save(out + ".pg2.png");
            printf("focus pg2 saved\n");
            QApplication::quit();
        });
    }
    if (args.contains("--quickedit-shot")) {
        int i = args.indexOf("--quickedit-shot");
        QString file = QFileInfo(args.value(i + 1)).absoluteFilePath();
        QString out = args.value(i + 2);
        QTimer::singleShot(1200, &win, [&win, file] {
            Entry e; e.path = file;
            e.name = QFileInfo(file).fileName();
            e.kind = Kind::Image;
            win.ensureQuickEdit()->openEdit(e);
        });
        QTimer::singleShot(2200, &app, [&win, &app, out] {
            win.grab().save(out);
            // Second shot: crop tool with handles.
            auto *qe = win.ensureQuickEdit();
            qe->setCropForTest(QRect(40, 40, 400, 300));
            QTimer::singleShot(300, &app, [&win, out] {
                win.grab().save(out + ".crop.png");
                printf("quickedit shots saved: %s\n", qPrintable(out));
                QApplication::quit();
            });
        });
    }
    if (args.contains("--screenshot")) {
        int i = args.indexOf("--screenshot");
        QString out = args.value(i + 1, "photon.png");
        QTimer::singleShot(1500, &app, [&win, out] {
            win.grab().save(out);
            printf("screenshot saved: %s\n", qPrintable(out));
            QApplication::quit();
        });
    }
    return app.exec();
}
