#pragma once

#include <QDir>
#include <QProcess>
#include <QTemporaryDir>
#include <memory>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#else
#include <signal.h>
#include <unistd.h>
#endif

namespace ifcn::large2ddwave {

// The window owns the whole run, including Python's optimizer and mapper.
// Keep scratch files on the output filesystem for atomic file replacement.
class WaveProcess final : public QProcess
{
public:
    WaveProcess(const QDir &output, QObject *parent)
        : QProcess(parent), scratch(std::make_shared<QTemporaryDir>(output.absoluteFilePath(".large-ui-XXXXXX")))
    {
#ifdef Q_OS_WIN
        // Attach before allowing Python to start any native helpers.
        connect(this, &QProcess::started, this, [this] {
            job = CreateJobObjectW(nullptr, nullptr);
            HANDLE child = OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE, FALSE,
                                       static_cast<DWORD>(processId()));
            const bool attached = job && child && AssignProcessToJobObject(job, child);
            if (child) CloseHandle(child);
            if (!attached) {
                kill();
                return;
            }
            write("start\n");
        });
#endif
    }

    void cancel()
    {
        blockSignals(true);
        if (state() != NotRunning && scratch && scratch->isValid()) {
            // The backend creates this directory just before publishing the
            // pair. If it won the race, let the short commit finish first.
            QDir run(scratch->path());
            if (!run.mkdir(".publishing") && run.exists(".publishing"))
                waitForFinished(5000);
        }
        if (state() != NotRunning) {
#ifdef Q_OS_WIN
            if (job) TerminateJobObject(job, 1);
#else
            // Never signal the application's own group, including during startup.
            const auto pid = static_cast<pid_t>(processId());
            if (pid > 0 && ::getpgid(pid) == pid) ::kill(-pid, SIGKILL);
#endif
            kill();
            waitForFinished();
        }
        scratch.reset();
    }

    ~WaveProcess() override
    {
        cancel();
#ifdef Q_OS_WIN
        if (job) CloseHandle(job);
#endif
    }

    // The loader retains the private result until it has finished reading.
    std::shared_ptr<QTemporaryDir> scratch;

private:
#ifdef Q_OS_WIN
    HANDLE job = nullptr;
#else
    void setupChildProcess() override
    {
        if (::setpgid(0, 0) != 0) ::_exit(1);
    }
#endif
};

} // namespace ifcn::large2ddwave
