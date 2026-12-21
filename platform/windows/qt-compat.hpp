#pragma once
// Qt-free stand-ins for the small Qt surface used by
// windows-mmdevice.hpp / windows-wasapi.hpp, for the FLTK Windows build
// only (compiled when VORACLE_FLTK_NO_QT is defined; the Qt desktop build
// never sees this header and keeps the real Qt types).
//
// Semantics mirror the used subset byte-for-byte where it matters:
//   * QByteArray  — byte string (std::string storage), fromStdString,
//                   operator==/!=, isEmpty, constData;
//   * QString     — UTF-8 string; fromWCharArray does a real
//                   WideCharToMultiByte(CP_UTF8) conversion, fromUtf8
//                   accepts both const char* and QByteArray;
//   * QList<T>    — std::vector wrapper (append/first/isEmpty/iteration);
//   * qWarning()  — streamed to stderr, newline on destruction;
//   * QPointer/QObject/QMetaObject::invokeMethod — direct call. The only
//                   user is MMDeviceNotificationClient::deliver()
//                   (hotplug), which the FLTK frontend does not use (it
//                   polls devices instead), so queued-delivery semantics
//                   are not needed here; the class only has to compile.
// Anything beyond this subset fails to compile loudly rather than
// silently changing behavior.
#include <cstddef>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

using qsizetype = std::ptrdiff_t;

class QByteArray {
    std::string data_;

public:
    QByteArray() = default;
    QByteArray(const char *s) : data_(s ? s : "") {}
    QByteArray(const std::string &s) : data_(s) {}
    static QByteArray fromStdString(const std::string &s) { return QByteArray(s); }
    static QByteArray fromRawData(const char *p, qsizetype n) {
        return QByteArray(std::string(p ? p : "", p ? std::size_t(n) : std::size_t(0)));
    }
    bool isEmpty() const { return data_.empty(); }
    qsizetype size() const { return qsizetype(data_.size()); }
    const char *constData() const { return data_.c_str(); }
    char *data() { return data_.data(); }
    std::string toStdString() const { return data_; }
    bool operator==(const QByteArray &o) const { return data_ == o.data_; }
    bool operator!=(const QByteArray &o) const { return data_ != o.data_; }
};

class QString {
    std::string u_;

public:
    QString() = default;
    QString(const char *s) : u_(s ? s : "") {}
    QString(const std::string &s) : u_(s) {}
    static QString fromUtf8(const char *s) { return QString(s ? s : ""); }
    static QString fromUtf8(const QByteArray &b) { return QString(b.toStdString()); }
    static QString fromLatin1(const char *s) { return QString(s ? s : ""); }
    static QString fromStdString(const std::string &s) { return QString(s); }
#ifdef _WIN32
    static QString fromWCharArray(const wchar_t *w) {
        if (!w) return {};
        const int n = ::WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
        if (n <= 0) return {};
        std::string out(std::size_t(n - 1), '\0');
        ::WideCharToMultiByte(CP_UTF8, 0, w, -1, out.data(), n, nullptr, nullptr);
        return QString(out);
    }
#endif
    bool isEmpty() const { return u_.empty(); }
    QByteArray toUtf8() const { return QByteArray(u_); }
    std::string toStdString() const { return u_; }
    bool operator==(const QString &o) const { return u_ == o.u_; }
    bool operator!=(const QString &o) const { return u_ != o.u_; }
    bool operator==(const char *s) const { return u_ == (s ? s : ""); }
    bool operator!=(const char *s) const { return !(*this == s); }
};

template <typename T>
class QList {
    std::vector<T> v_;

public:
    void append(const T &t) { v_.push_back(t); }
    bool isEmpty() const { return v_.empty(); }
    qsizetype size() const { return qsizetype(v_.size()); }
    const T &first() const { return v_.front(); }
    T &first() { return v_.front(); }
    auto begin() { return v_.begin(); }
    auto end() { return v_.end(); }
    auto begin() const { return v_.begin(); }
    auto end() const { return v_.end(); }
};

class QDebugShim {
    std::string buf_;

    void add(const char *s) {
        if (!buf_.empty()) buf_ += ' ';
        buf_ += (s ? s : "");
    }
    void add(const std::string &s) { add(s.c_str()); }

public:
    QDebugShim() = default;
    QDebugShim(const QDebugShim &) = delete;
    QDebugShim &operator=(const QDebugShim &) = delete;
    QDebugShim(QDebugShim &&o) noexcept : buf_(std::move(o.buf_)) { o.buf_.clear(); }
    QDebugShim &operator=(QDebugShim &&o) noexcept {
        buf_ = std::move(o.buf_);
        o.buf_.clear();
        return *this;
    }
    ~QDebugShim() {
        if (!buf_.empty()) std::fprintf(stderr, "%s\n", buf_.c_str());
        std::fflush(stderr);
    }
    QDebugShim &operator<<(const char *s) { add(s); return *this; }
    QDebugShim &operator<<(const std::string &s) { add(s); return *this; }
    QDebugShim &operator<<(const QString &s) { add(s.toStdString()); return *this; }
    QDebugShim &operator<<(const QByteArray &s) { add(s.toStdString()); return *this; }
    QDebugShim &operator<<(int v) { add(std::to_string(v)); return *this; }
    QDebugShim &operator<<(unsigned v) { add(std::to_string(v)); return *this; }
    QDebugShim &operator<<(long v) { add(std::to_string(v)); return *this; }
    QDebugShim &operator<<(unsigned long v) { add(std::to_string(v)); return *this; }
    QDebugShim &operator<<(long long v) { add(std::to_string(v)); return *this; }
    QDebugShim &operator<<(unsigned long long v) { add(std::to_string(v)); return *this; }
};

inline QDebugShim qWarning() { return QDebugShim(); }

class QObject {
public:
    virtual ~QObject() = default;
};

template <typename T>
class QPointer {
    T *p_ = nullptr;

public:
    QPointer() = default;
    QPointer(T *p) : p_(p) {}
    T *data() const { return p_; }
    T *operator->() const { return p_; }
    explicit operator bool() const { return p_ != nullptr; }
};

namespace Qt {
enum ConnectionType {
    AutoConnection,
    BlockingQueuedConnection,
    UniqueConnection,
    DirectConnection,
    QueuedConnection
};
}  // namespace Qt

struct QMetaObject {
    template <typename F>
    static bool invokeMethod(QObject *, F &&f, int) {
        f();
        return true;
    }
};
