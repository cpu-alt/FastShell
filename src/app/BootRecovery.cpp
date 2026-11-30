// Copyright 2026 FastShell contributors. Apache-2.0.
#include "app/BootRecovery.h"

#include <QDateTime>

namespace recovery {

QString interruptName(Interrupt interrupt) {
    switch (interrupt) {
    case Interrupt::None: return QStringLiteral("none");
    case Interrupt::Break: return QStringLiteral("break");
    case Interrupt::Escape: return QStringLiteral("esc");
    case Interrupt::CtrlCaret: return QStringLiteral("ctrl+^");
    case Interrupt::Enter: return QStringLiteral("enter");
    case Interrupt::CtrlB: return QStringLiteral("ctrl+b");
    case Interrupt::CtrlC: return QStringLiteral("ctrl+c");
    case Interrupt::Space: return QStringLiteral("space");
    case Interrupt::ModeButton: return QStringLiteral("mode-button");
    }
    return {};
}

bool parseInterrupt(const QString &name, Interrupt *out) {
    const QString n = name.trimmed().toLower();
    static const QList<std::pair<QString, Interrupt>> names{
        {QStringLiteral("break"), Interrupt::Break},   {QStringLiteral("esc"), Interrupt::Escape},
        {QStringLiteral("escape"), Interrupt::Escape}, {QStringLiteral("enter"), Interrupt::Enter},
        {QStringLiteral("ctrl+^"), Interrupt::CtrlCaret}, {QStringLiteral("ctrl+shift+6"), Interrupt::CtrlCaret},
        {QStringLiteral("ctrl+b"), Interrupt::CtrlB},  {QStringLiteral("ctrl+c"), Interrupt::CtrlC},
        {QStringLiteral("space"), Interrupt::Space},   {QStringLiteral("wait"), Interrupt::None},
        {QStringLiteral("none"), Interrupt::None}};
    for (const auto &[key, value] : names) {
        if (key == n) {
            *out = value;
            return true;
        }
    }
    return false;
}

QByteArray interruptBytes(Interrupt interrupt) {
    switch (interrupt) {
    case Interrupt::Escape: return "\x1b";
    case Interrupt::CtrlCaret: return "\x1e";
    case Interrupt::Enter: return "\r";
    case Interrupt::CtrlB: return "\x02";
    case Interrupt::CtrlC: return "\x03";
    case Interrupt::Space: return " ";
    default: return {};
    }
}

const QRegularExpression &bootPromptPattern() {
    static const QRegularExpression re(
        QStringLiteral(R"((rommon\s*\d*\s*>|^\s*switch:\s*$|^\s*loader>\s*$|^\s*\S*boot(rom|loader)?\s*>\s*$|startup menu|password recovery procedure))"),
        QRegularExpression::CaseInsensitiveOption);
    return re;
}

bool reachedBootPrompt(const QStringList &lines, const QRegularExpression &pattern) {
    const qsizetype from = std::max<qsizetype>(0, lines.size() - 6);
    for (qsizetype i = from; i < lines.size(); ++i) {
        if (pattern.match(lines.at(i)).hasMatch()) return true;
    }
    return false;
}

bool needsUser(const QString &command) {
    static const QRegularExpression placeholder(QStringLiteral(R"(<[A-Za-z_][^<>]*>)"));
    return placeholder.match(command).hasMatch();
}

const QList<Procedure> &procedures() {
    static const QList<Procedure> list = [] {
        QList<Procedure> l;

        const Step routerBoot{
            QStringLiteral("Power-cycle the router (switch off, wait 5 s, switch on), then interrupt the boot: FastShell sends "
                           "a BREAK every 0.5 s until \"rommon 1 >\" shows. Break only works during the first 60 s."),
            {}};
        const Step routerIgnoreConfig{
            QStringLiteral("At \"rommon 1 >\": boot without reading the startup configuration (register 0x2142), then restart."),
            {QStringLiteral("confreg 0x2142"), QStringLiteral("reset")},
            true};
        const Step routerNoDialog{
            QStringLiteral("The router boots empty. At \"Would you like to enter the initial configuration dialog? [yes/no]:\" "
                           "answer no, then press Enter until \"Router>\"."),
            {QStringLiteral("no"), QString()}};

        l << Procedure{
            QStringLiteral("cisco-router-reset"),
            QStringLiteral("Cisco router: factory reset without the password"),
            QStringLiteral("ISR 800 / 1900 / 2900 / 3900 (ISR G2), ISR 4000"),
            QStringLiteral("ROMMON, register 0x2142, erase the configuration, register 0x2102. The IOS image is kept."),
            Interrupt::Break,
            QStringLiteral(R"(rommon\s*\d*\s*>)"),
            {routerBoot, routerIgnoreConfig, routerNoDialog,
             Step{QStringLiteral("Erase the stored configuration. erase asks \"[confirm]\": Enter."),
                  {QStringLiteral("enable"), QStringLiteral("erase startup-config"), QString()},
                  true},
             Step{QStringLiteral("Restore the normal boot (register 0x2102)."),
                  {QStringLiteral("configure terminal"), QStringLiteral("config-register 0x2102"), QStringLiteral("end")}},
             Step{QStringLiteral("Reload. \"System configuration has been modified. Save? [yes/no]\": no. "
                                 "\"Proceed with reload? [confirm]\": Enter."),
                  {QStringLiteral("reload")},
                  true},
             Step{QStringLiteral("Check: after the reload, \"show version\" ends with \"Configuration register is 0x2102\" "
                                 "and \"show startup-config\" says \"startup-config is not present\"."),
                  {QStringLiteral("show version | include register")}}}};

        l << Procedure{
            QStringLiteral("cisco-router-password"),
            QStringLiteral("Cisco router: password recovery (keep the configuration)"),
            QStringLiteral("ISR 800 / 1900 / 2900 / 3900 (ISR G2), ISR 4000"),
            QStringLiteral("ROMMON, register 0x2142, load the old configuration, set new passwords, register 0x2102."),
            Interrupt::Break,
            QStringLiteral(R"(rommon\s*\d*\s*>)"),
            {routerBoot, routerIgnoreConfig, routerNoDialog,
             Step{QStringLiteral("Load the stored configuration (\"Destination filename [running-config]?\": Enter). "
                                 "The prompt takes the old hostname."),
                  {QStringLiteral("enable"), QStringLiteral("copy startup-config running-config"), QString()}},
             Step{QStringLiteral("Type the new passwords yourself (FastShell never types them), then restore register 0x2102."),
                  {QStringLiteral("configure terminal"), QStringLiteral("enable secret <NEW_ENABLE_SECRET>"),
                   QStringLiteral("username <USER> secret <NEW_PASSWORD>"), QStringLiteral("config-register 0x2102"),
                   QStringLiteral("end")}},
             Step{QStringLiteral("Interfaces loaded this way are often shut down: check, \"no shutdown\" where needed, then save."),
                  {QStringLiteral("show ip interface brief"), QStringLiteral("copy running-config startup-config"), QString()}}}};

        const Step catalystBoot{
            QStringLiteral("Unplug the power cord. Hold the Mode button (front, left), plug the power back, keep holding "
                           "about 15 s until the SYST LED turns amber then green, release: the prompt is \"switch:\". "
                           "FastShell waits for it (only you can press the button)."),
            {}};

        l << Procedure{
            QStringLiteral("cisco-catalyst-reset"),
            QStringLiteral("Cisco Catalyst switch: factory reset without the password"),
            QStringLiteral("Catalyst 2960 / 2960-C / 2960-X / 3560 / 3750 (IOS)"),
            QStringLiteral("Mode button, switch: prompt, delete config.text and vlan.dat, boot."),
            Interrupt::ModeButton,
            QStringLiteral(R"(^\s*switch:\s*$)"),
            {catalystBoot,
             Step{QStringLiteral("Open the flash and list it: config.text (configuration) and vlan.dat (VLANs) should be there. "
                                 "If the switch says the password-recovery mechanism is disabled, answer y to the reset it offers."),
                  {QStringLiteral("flash_init"), QStringLiteral("dir flash:")}},
             Step{QStringLiteral("Delete the configuration and the VLANs (each asks \"(y/n)?\": y). A \"no such file\" error is harmless."),
                  {QStringLiteral("delete flash:config.text"), QStringLiteral("y"), QStringLiteral("delete flash:private-config.text"),
                   QStringLiteral("y"), QStringLiteral("delete flash:vlan.dat"), QStringLiteral("y")},
                  true},
             Step{QStringLiteral("Boot. At the initial configuration dialog answer no, then Enter until \"Switch>\"."),
                  {QStringLiteral("boot")}},
             Step{QStringLiteral("Check: no configuration, only VLAN 1 and the default VLANs."),
                  {QStringLiteral("enable"), QStringLiteral("show vlan brief")}}}};

        l << Procedure{
            QStringLiteral("cisco-catalyst-password"),
            QStringLiteral("Cisco Catalyst switch: password recovery (keep the configuration)"),
            QStringLiteral("Catalyst 2960 / 2960-C / 2960-X / 3560 / 3750 (IOS)"),
            QStringLiteral("Mode button, rename config.text so it is not loaded, boot, load it back by hand, new passwords."),
            Interrupt::ModeButton,
            QStringLiteral(R"(^\s*switch:\s*$)"),
            {catalystBoot,
             Step{QStringLiteral("Open the flash and put the configuration aside."),
                  {QStringLiteral("flash_init"), QStringLiteral("dir flash:"), QStringLiteral("rename flash:config.text flash:config.old")}},
             Step{QStringLiteral("Boot. At the initial configuration dialog answer no, then Enter until \"Switch>\"."),
                  {QStringLiteral("boot")}},
             Step{QStringLiteral("Put the configuration back and load it (\"Destination filename [running-config]?\": Enter)."),
                  {QStringLiteral("enable"), QStringLiteral("rename flash:config.old flash:config.text"), QString(),
                   QStringLiteral("copy flash:config.text system:running-config"), QString()}},
             Step{QStringLiteral("Type the new passwords yourself (FastShell never types them), then save."),
                  {QStringLiteral("configure terminal"), QStringLiteral("enable secret <NEW_ENABLE_SECRET>"),
                   QStringLiteral("username <USER> secret <NEW_PASSWORD>"), QStringLiteral("end"),
                   QStringLiteral("copy running-config startup-config"), QString()}}}};

        l << Procedure{
            QStringLiteral("cisco-cat9k-reset"),
            QStringLiteral("Cisco Catalyst 9000: factory reset without the password"),
            QStringLiteral("Catalyst 9200 / 9300 / 9500 (IOS XE)"),
            QStringLiteral("Mode button, switch: prompt, ignore the startup configuration, then erase it."),
            Interrupt::ModeButton,
            QStringLiteral(R"(^\s*switch:\s*$)"),
            {Step{QStringLiteral("Unplug the power. Hold the Mode button, plug the power back, release when the SYST LED "
                                 "blinks / the console shows \"switch:\"."),
                  {}},
             Step{QStringLiteral("Boot without the startup configuration."),
                  {QStringLiteral("SWITCH_IGNORE_STARTUP_CFG=1"), QStringLiteral("boot")},
                  true},
             Step{QStringLiteral("Answer no to the initial dialog, then erase the configuration and turn the setting back off."),
                  {QStringLiteral("enable"), QStringLiteral("write erase"), QString(), QStringLiteral("configure terminal"),
                   QStringLiteral("no system ignore startupconfig switch all"), QStringLiteral("end")},
                  true},
             Step{QStringLiteral("Reload (do not save if asked)."), {QStringLiteral("reload")}, true}}};

        l << Procedure{
            QStringLiteral("cisco-c1200-recovery"),
            QStringLiteral("Cisco Catalyst 1200 / 1300, CBS 250 / 350: password recovery or reset"),
            QStringLiteral("Catalyst 1200, Catalyst 1300, Business 250 / 350"),
            QStringLiteral("Console at 115200 (autobaud: press Enter twice). Ctrl+Shift+6 during the boot (\"Press "
                           "Ctrl+Shift+6 key\", U-Boot) opens the startup menu; its Password Recovery entry boots once "
                           "without the passwords. A factory reset: hold the Reset button 16 to 20 s (the console says "
                           "\"do not release the button for 16-20 seconds\"), or the CLI steps below. After a reset: "
                           "cisco / cisco, then a new user and password are required."),
            Interrupt::CtrlCaret,
            QStringLiteral(R"(startup menu|password recovery|boot menu|\[\d\].*recovery)"),
            {Step{QStringLiteral("Power-cycle the switch, then interrupt the boot: FastShell sends Ctrl+Shift+6 until the "
                                 "startup menu shows (CBS 250/350: Esc, \"press RETURN or Esc. to abort\")."),
                  {}},
             Step{QStringLiteral("In the Startup Menu, type the number of \"Password Recovery Procedure\" as shown on screen "
                                 "(the numbers change with the firmware), then let it boot: the next login ignores the passwords."),
                  {}},
             Step{QStringLiteral("Log in, set a new account yourself, save."),
                  {QStringLiteral("configure terminal"), QStringLiteral("username <USER> privilege 15 password <NEW_PASSWORD>"),
                   QStringLiteral("end"), QStringLiteral("write memory"), QStringLiteral("y")}},
             Step{QStringLiteral("Factory reset instead (logged in): erase the startup configuration and reload."),
                  {QStringLiteral("delete startup-config"), QStringLiteral("y"), QStringLiteral("reload"), QStringLiteral("y")},
                  true}}};

        l << Procedure{
            QStringLiteral("cisco-ios-erase"),
            QStringLiteral("Cisco IOS: factory reset when logged in"),
            QStringLiteral("Any Cisco IOS router or switch, at the \"#\" prompt"),
            QStringLiteral("No boot interruption: erase the configuration (and the VLANs on a switch), reload without saving."),
            Interrupt::None,
            QString(),
            {Step{QStringLiteral("Erase the configuration (\"[confirm]\": Enter)."),
                  {QStringLiteral("write erase"), QString()},
                  true},
             Step{QStringLiteral("Switch only: delete the VLANs (\"Delete filename [vlan.dat]?\": Enter, \"[confirm]\": Enter)."),
                  {QStringLiteral("delete flash:vlan.dat"), QString(), QString()},
                  true},
             Step{QStringLiteral("Reload. \"Save? [yes/no]\": no. \"Proceed with reload? [confirm]\": Enter."),
                  {QStringLiteral("reload")},
                  true}}};
        return l;
    }();
    return list;
}

const Procedure *findProcedure(const QString &id) {
    for (const Procedure &p : procedures()) {
        if (p.id.compare(id.trimmed(), Qt::CaseInsensitive) == 0) return &p;
    }
    return nullptr;
}

QString describe(const Procedure &p) {
    QString out = QStringLiteral("%1 (%2)\nModels: %3\n%4\nBoot interruption: %5\n")
                      .arg(p.name, p.id, p.models, p.summary, interruptName(p.interrupt));
    int n = 1;
    for (const Step &s : p.steps) {
        out += QStringLiteral("\n%1. %2%3\n").arg(n++).arg(s.disruptive ? QStringLiteral("[disruptive] ") : QString(), s.text);
        for (const QString &c : s.commands) {
            out += QStringLiteral("   %1%2\n").arg(c.isEmpty() ? QStringLiteral("<Enter>") : c,
                                                     needsUser(c) ? QStringLiteral("   (the user types it)") : QString());
        }
    }
    return out;
}

// --- BootInterrupter --------------------------------------------------------------

BootInterrupter::BootInterrupter(Fire fire, Tail tail, QRegularExpression until, int timeoutMs, QObject *parent)
    : QObject(parent), m_fire(std::move(fire)), m_tail(std::move(tail)), m_until(std::move(until)), m_timeoutMs(timeoutMs) {
    connect(&m_timer, &QTimer::timeout, this, &BootInterrupter::tick);
}

void BootInterrupter::start() {
    if (m_timer.isActive() || m_done) return;
    m_started = QDateTime::currentMSecsSinceEpoch();
    m_timer.start(intervalMs);
    tick();
}

void BootInterrupter::stop() {
    finish(false);
}

void BootInterrupter::tick() {
    if (m_done) return;
    if (reachedBootPrompt(m_tail(), m_until)) return finish(true);
    if (QDateTime::currentMSecsSinceEpoch() - m_started >= m_timeoutMs) return finish(false);
    if (!m_fire()) return finish(false);
    ++m_fired;
}

void BootInterrupter::finish(bool matched) {
    if (m_done) return;
    m_done = true;
    m_timer.stop();
    Q_EMIT finished(matched, double(QDateTime::currentMSecsSinceEpoch() - m_started) / 1000.0);
}

}  // namespace recovery
