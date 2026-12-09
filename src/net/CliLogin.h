// Copyright 2026 FastShell contributors. Apache-2.0.
//
// Some switches (FS S3200 in KT-NOS) ask for the login a second time once the
// SSH login is done: "Press <Enter> to continue...", then "Username:" and
// "Password:" of their own CLI. CliLogin answers that second login once, with
// the account the user just typed for SSH: Enter at the banner, the SSH user
// at Username:, the SSH password at the Password: that follows. The password
// stays in memory for the connection only and is typed into the channel (the
// device does not echo it): never shown, never logged.
//
// Only one attempt: a refused CLI login is left to the user (some switches
// block SSH after 5 failures). Only right after the SSH login (the first
// seconds and lines of the shell), and never once the user types something.
#pragma once

#include <QByteArray>
#include <QString>

class CliLogin {
public:
    CliLogin(QString user, QString password);

    // The shell printed data (msSinceShell = time since the shell opened).
    // Returns the keys to send to the device ("" = nothing).
    QByteArray onOutput(const char *data, qsizetype length, qint64 msSinceShell);
    // The user typed something: they take over, CliLogin stops.
    void onUserInput() { m_active = false; }

    bool active() const { return m_active; }
    // What was answered, for a test or a note ("enter", "user", "password").
    bool answeredEnter() const { return m_enter; }
    bool answeredUser() const { return m_user; }
    bool answeredPassword() const { return m_password; }

    // Only within this delay after the shell opened, and that much output.
    static constexpr qint64 WindowMs = 30000;
    static constexpr qsizetype MaxOutput = 16 * 1024;

private:
    void stop();

    QString m_userName;
    QByteArray m_secret;
    QString m_tail;  // the last characters printed, without escape sequences
    qsizetype m_seen = 0;
    bool m_active = true;
    bool m_enter = false;
    bool m_user = false;
    bool m_password = false;
};
