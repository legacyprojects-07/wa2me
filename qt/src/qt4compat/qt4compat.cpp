#include "qt4compat.h"

SignalHook::SignalHook(bool singleShot) : m_singleShot(singleShot) {}

void SignalHook::finishUp() {
    if (!m_singleShot) return;
    m_f0 = wa::function<void()>();
    m_f1s = wa::function<void(const QString &)>();
    m_f2ss = wa::function<void(const QString &, const QString &)>();
    m_f3i = wa::function<void(int, int, int)>();
    m_fsbs = wa::function<void(const QString &, bool, const QString &)>();
    deleteLater();
}

void SignalHook::attach0(QObject *sender, const char *signal,
                        const wa::function<void()> &fn, bool singleShot) {
    if (!sender || !fn) return;
    SignalHook *hook = new SignalHook(singleShot);
    hook->m_f0 = fn;
    connect(sender, signal, hook, SLOT(run0()));
    connect(sender, SIGNAL(destroyed()), hook, SLOT(deleteLater()));
}

void SignalHook::attach1s(QObject *sender, const char *signal,
                        const wa::function<void(const QString &)> &fn, bool singleShot) {
    if (!sender || !fn) return;
    SignalHook *hook = new SignalHook(singleShot);
    hook->m_f1s = fn;
    connect(sender, signal, hook, SLOT(run1s(QString)));
    connect(sender, SIGNAL(destroyed()), hook, SLOT(deleteLater()));
}

void SignalHook::attach2ss(QObject *sender, const char *signal,
                        const wa::function<void(const QString &, const QString &)> &fn,
                        bool singleShot) {
    if (!sender || !fn) return;
    SignalHook *hook = new SignalHook(singleShot);
    hook->m_f2ss = fn;
    connect(sender, signal, hook, SLOT(run2ss(QString,QString)));
    connect(sender, SIGNAL(destroyed()), hook, SLOT(deleteLater()));
}

void SignalHook::attach3i(QObject *sender, const char *signal,
                        const wa::function<void(int, int, int)> &fn, bool singleShot) {
    if (!sender || !fn) return;
    SignalHook *hook = new SignalHook(singleShot);
    hook->m_f3i = fn;
    connect(sender, signal, hook, SLOT(run3i(int,int,int)));
    connect(sender, SIGNAL(destroyed()), hook, SLOT(deleteLater()));
}

void SignalHook::attachSBS(QObject *sender, const char *signal,
                        const wa::function<void(const QString &, bool, const QString &)> &fn,
                        bool singleShot) {
    if (!sender || !fn) return;
    SignalHook *hook = new SignalHook(singleShot);
    hook->m_fsbs = fn;
    connect(sender, signal, hook, SLOT(runSBS(QString,bool,QString)));
    connect(sender, SIGNAL(destroyed()), hook, SLOT(deleteLater()));
}

void SignalHook::run0() {
    const wa::function<void()> fn = m_f0;
    finishUp();
    if (fn) fn();
}

void SignalHook::run1s(const QString &a) {
    const wa::function<void(const QString &)> fn = m_f1s;
    finishUp();
    if (fn) fn(a);
}

void SignalHook::run2ss(const QString &a, const QString &b) {
    const wa::function<void(const QString &, const QString &)> fn = m_f2ss;
    finishUp();
    if (fn) fn(a, b);
}

void SignalHook::run3i(int a, int b, int c) {
    const wa::function<void(int, int, int)> fn = m_f3i;
    finishUp();
    if (fn) fn(a, b, c);
}

void SignalHook::runSBS(const QString &a, bool b, const QString &c) {
    const wa::function<void(const QString &, bool, const QString &)> fn = m_fsbs;
    finishUp();
    if (fn) fn(a, b, c);
}
