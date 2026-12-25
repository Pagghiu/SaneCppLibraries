#include "Libraries/Foundation/Platform.h"
#include "Libraries/Strings/StringView.h"
static_assert(SC_PLATFORM_APPLE && SC_PLATFORM_INTEL && SC_PLATFORM_64_BIT);
extern "C" int puts(const char*);
extern "C" int kqueue();
extern "C" int close(int);
struct Event {
    unsigned long ident;
    short filter;
    unsigned short flags;
    unsigned int fflags;
    long data;
    void* udata;
};
struct Timeout { long seconds, nanoseconds; };
extern "C" int kevent(int, const Event*, int, Event*, int, const Timeout*);
int main() {
    using namespace SC;
    auto utf8 = "café"_u8;
    if (utf8.sizeInBytes() != 5 || !utf8.isNullTerminated() || utf8 != "café"_u8) return 7;
    puts("PASS: SC StringView UTF-8");
    puts("SC Apple x86-64 platform selected");
    int queue = kqueue();
    if (queue < 0) return 1;
    Event event{1, -10, 0x21, 0, 0, &queue};
    if (kevent(queue, &event, 1, nullptr, 0, nullptr) != 0) return 2;
    event.flags = 0;
    event.fflags = 0x01000000;
    if (kevent(queue, &event, 1, nullptr, 0, nullptr) != 0) return 3;
    Timeout timeout{1, 0}, TimeoutZero{};
    Event result{};
    if (kevent(queue, nullptr, 0, &result, 1, &timeout) != 1) return 4;
    if (result.ident != 1 || result.filter != -10 || result.udata != &queue) return 5;
    if (kevent(queue, nullptr, 0, &result, 1, &TimeoutZero) != 0) return 6;
    puts("PASS: EVFILT_USER, NOTE_TRIGGER, payload and EV_CLEAR");
    return close(queue);
}
