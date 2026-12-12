#pragma once
// wa::function — a small std::function replacement.
//
// Why this exists: Symbian's STL is **STLport 5**, which predates C++11 and has
// no <functional> std::function (nor shared_ptr, unique_ptr, initializer_list,
// <random>…). The client only needs "store a callable, call it later, copy it,
// and tell whether it is empty", so this header provides exactly that for
// 0..3 arguments.
//
// C++98 type erasure via a virtual call and clone. Callers of overloaded
// APIs must select the callback signature explicitly; there is no decltype or
// expression-SFINAE on GCCE 4.4.1.

namespace wa {

template <typename Signature> class function;

// ── function<R()> ──────────────────────────────────────────────────────────
template <typename R>
class function<R()> {
public:
    function() : impl_(0) {}
    function(const function &other) : impl_(other.impl_ ? other.impl_->clone() : 0) {}
    ~function() { delete impl_; }

    function &operator=(const function &other) {
        if (this != &other) {
            Impl *copy = other.impl_ ? other.impl_->clone() : 0;
            delete impl_;
            impl_ = copy;
        }
        return *this;
    }

    template <typename F>
    function(const F &fn)
        : impl_(new Holder<F>(fn)) {}

    bool valid() const { return impl_ != 0; }
    operator bool() const { return impl_ != 0; }
    void clear() { delete impl_; impl_ = 0; }

    R operator()() const { return impl_ ? impl_->call() : R(); }

private:
    struct Impl {
        virtual ~Impl() {}
        virtual R call() = 0;
        virtual Impl *clone() const = 0;
    };
    template <typename F> struct Holder : Impl {
        F fn;
        explicit Holder(const F &f) : fn(f) {}
        R call() { return fn(); }
        Impl *clone() const { return new Holder(fn); }
    };

    Impl *impl_;
};

// ── function<R(A1)> ────────────────────────────────────────────────────────
template <typename R, typename A1>
class function<R(A1)> {
public:
    function() : impl_(0) {}
    function(const function &other) : impl_(other.impl_ ? other.impl_->clone() : 0) {}
    ~function() { delete impl_; }

    function &operator=(const function &other) {
        if (this != &other) {
            Impl *copy = other.impl_ ? other.impl_->clone() : 0;
            delete impl_;
            impl_ = copy;
        }
        return *this;
    }

    template <typename F>
    function(const F &fn)
        : impl_(new Holder<F>(fn)) {}

    bool valid() const { return impl_ != 0; }
    operator bool() const { return impl_ != 0; }
    void clear() { delete impl_; impl_ = 0; }

    R operator()(A1 a1) const { return impl_ ? impl_->call(a1) : R(); }

private:
    struct Impl {
        virtual ~Impl() {}
        virtual R call(A1) = 0;
        virtual Impl *clone() const = 0;
    };
    template <typename F> struct Holder : Impl {
        F fn;
        explicit Holder(const F &f) : fn(f) {}
        R call(A1 a1) { return fn(a1); }
        Impl *clone() const { return new Holder(fn); }
    };

    Impl *impl_;
};

// ── function<R(A1, A2)> ────────────────────────────────────────────────────
template <typename R, typename A1, typename A2>
class function<R(A1, A2)> {
public:
    function() : impl_(0) {}
    function(const function &other) : impl_(other.impl_ ? other.impl_->clone() : 0) {}
    ~function() { delete impl_; }

    function &operator=(const function &other) {
        if (this != &other) {
            Impl *copy = other.impl_ ? other.impl_->clone() : 0;
            delete impl_;
            impl_ = copy;
        }
        return *this;
    }

    template <typename F>
    function(const F &fn)
        : impl_(new Holder<F>(fn)) {}

    bool valid() const { return impl_ != 0; }
    operator bool() const { return impl_ != 0; }
    void clear() { delete impl_; impl_ = 0; }

    R operator()(A1 a1, A2 a2) const { return impl_ ? impl_->call(a1, a2) : R(); }

private:
    struct Impl {
        virtual ~Impl() {}
        virtual R call(A1, A2) = 0;
        virtual Impl *clone() const = 0;
    };
    template <typename F> struct Holder : Impl {
        F fn;
        explicit Holder(const F &f) : fn(f) {}
        R call(A1 a1, A2 a2) { return fn(a1, a2); }
        Impl *clone() const { return new Holder(fn); }
    };

    Impl *impl_;
};

// ── function<R(A1, A2, A3)> ────────────────────────────────────────────────
template <typename R, typename A1, typename A2, typename A3>
class function<R(A1, A2, A3)> {
public:
    function() : impl_(0) {}
    function(const function &other) : impl_(other.impl_ ? other.impl_->clone() : 0) {}
    ~function() { delete impl_; }

    function &operator=(const function &other) {
        if (this != &other) {
            Impl *copy = other.impl_ ? other.impl_->clone() : 0;
            delete impl_;
            impl_ = copy;
        }
        return *this;
    }

    template <typename F>
    function(const F &fn)
        : impl_(new Holder<F>(fn)) {}

    bool valid() const { return impl_ != 0; }
    operator bool() const { return impl_ != 0; }
    void clear() { delete impl_; impl_ = 0; }

    R operator()(A1 a1, A2 a2, A3 a3) const {
        return impl_ ? impl_->call(a1, a2, a3) : R();
    }

private:
    struct Impl {
        virtual ~Impl() {}
        virtual R call(A1, A2, A3) = 0;
        virtual Impl *clone() const = 0;
    };
    template <typename F> struct Holder : Impl {
        F fn;
        explicit Holder(const F &f) : fn(f) {}
        R call(A1 a1, A2 a2, A3 a3) { return fn(a1, a2, a3); }
        Impl *clone() const { return new Holder(fn); }
    };

    Impl *impl_;
};

} // namespace wa
