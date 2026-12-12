#include <Utilities/Interfaces/ITime.h>

#include <chrono>

// 上游 macOSBase.mm 同时定义 Cocoa 应用入口。宿主工具只消费它的单调微秒时钟契约。
int64_t getUSec(bool /*precise*/)
{
    return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}
