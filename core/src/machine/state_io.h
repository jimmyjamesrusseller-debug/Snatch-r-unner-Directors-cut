// Reads or writes a machine snapshot (save state) with one function per component, so saving
// and loading always cover the same fields in the same order.
#pragma once

#include <cstdint>
#include <cstring>
#include <type_traits>
#include <vector>

namespace snr {

class StateIo {
public:
    // Saving: appends to out.
    explicit StateIo(std::vector<uint8_t>& out) : out_(&out) {}
    // Loading: reads from data; ok() turns false on a short or malformed snapshot.
    StateIo(const uint8_t* data, size_t size) : in_(data), size_(size) {}

    bool saving() const { return out_ != nullptr; }
    bool ok() const { return ok_; }
    bool atEnd() const { return pos_ == size_; }

    void bytes(void* p, size_t n) {
        if (saving()) {
            const uint8_t* b = static_cast<const uint8_t*>(p);
            out_->insert(out_->end(), b, b + n);
        } else if (ok_ && size_ - pos_ >= n) {
            std::memcpy(p, in_ + pos_, n);
            pos_ += n;
        } else {
            ok_ = false;
        }
    }
    template <class T>
    void pod(T& v) {
        static_assert(std::is_trivially_copyable<T>::value, "plain data only");
        bytes(&v, sizeof v);
    }
    // A vector of plain values; on load its size must match unless resizable.
    template <class T>
    void vec(std::vector<T>& v, bool resizable = false) {
        static_assert(std::is_trivially_copyable<T>::value, "plain data only");
        uint32_t n = uint32_t(v.size());
        pod(n);
        if (!saving()) {
            if (!ok_ || (!resizable && n != v.size()) || n > (size_ - pos_) / (sizeof(T) ? sizeof(T) : 1)) {
                ok_ = false;
                return;
            }
            v.resize(n);
        }
        if (n) bytes(v.data(), size_t(n) * sizeof(T));
    }
    void fail() { ok_ = false; }

private:
    std::vector<uint8_t>* out_ = nullptr;
    const uint8_t* in_ = nullptr;
    size_t size_ = 0, pos_ = 0;
    bool ok_ = true;
};

}  // namespace snr
