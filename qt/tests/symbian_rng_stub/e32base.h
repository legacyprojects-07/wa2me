// Minimal host-only stand-in: exercises the adapter, not the actual Symbian OS.
#ifndef OPENKNOT_TEST_E32BASE_H
#define OPENKNOT_TEST_E32BASE_H
typedef int TInt;
typedef unsigned char TUint8;
const TInt KErrNone = 0;
class TPtr8 {
public:
    TPtr8(TUint8 *ptr, TInt length, TInt maximum)
        : ptr_(ptr), length_(length), maximum_(maximum) {}
    TInt Length() const { return length_; }
    void SetLength(TInt length) { length_ = length; }
    TUint8 *Ptr() { return ptr_; }
    TInt MaxLength() const { return maximum_; }
private:
    TUint8 *ptr_;
    TInt length_, maximum_;
};
// A host test exception represents a Symbian leave.
#define TRAPD(code, expression) TInt code = KErrNone; try { expression; } catch (TInt value) { code = value; }
#endif
