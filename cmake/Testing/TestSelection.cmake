# 只让本次 CTest 消费选择，避免子进程中的独立 CTest 继承外层筛选。
if(DEFINED ENV{PANGU_CTEST_SELECTION})
    string(REPLACE "," ";" selection "$ENV{PANGU_CTEST_SELECTION}")
    unset(ENV{PANGU_CTEST_SELECTION})
    list(POP_FRONT selection tier)
    set_property(GLOBAL PROPERTY PANGU_CTEST_TIER "${tier}")
    set_property(GLOBAL PROPERTY PANGU_CTEST_AREAS "${selection}")
endif()
