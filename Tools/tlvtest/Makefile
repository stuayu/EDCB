# Linux/macOSで実行する試験。 make -C Tools/tlvtest
D = ../../EpgDataCap3/EpgDataCap3
CPP17 = tlvtest.cpp $(addprefix $(D)/,AribDescriptor.cpp ARIB8CharDecode.cpp DecodeUtil.cpp EpgDataCap3.cpp EpgDataCap3Main.cpp EpgDBUtil.cpp) \
        $(addprefix ../../Common/,EpgTimerUtil.cpp PathUtil.cpp StringUtil.cpp TimeUtil.cpp TSBuffUtil.cpp TSPacketUtil.cpp)
CPP20 = $(D)/MmtSi.cpp $(wildcard $(D)/aribtlv/src/*.cpp)
CXXFLAGS ?= -g -O1
BUILD ?= obj

test: $(BUILD)/tlvtest
	$(BUILD)/tlvtest

$(BUILD)/tlvdump: $(BUILD)/tlvtest tlvdump.cpp
	$(CXX) -std=c++17 $(CXXFLAGS) -I$(D) -include $(D)/stdafx.h -c tlvdump.cpp -o $(BUILD)/dump.obj
	$(CXX) $(CXXFLAGS) $(filter-out $(BUILD)/tlvtest.o,$(wildcard $(BUILD)/*.o)) $(BUILD)/dump.obj -o $@ -pthread

$(BUILD)/tlvtest: $(CPP17) $(CPP20) ../../Common/TlvUtil.h
	mkdir -p $(BUILD)
	for f in $(CPP20); do $(CXX) -std=c++20 $(CXXFLAGS) -I$(D)/aribtlv/include -c $$f -o $(BUILD)/$$(basename $$f .cpp).o || exit 1; done
	for f in $(CPP17); do $(CXX) -std=c++17 $(CXXFLAGS) -I$(D) -include $(D)/stdafx.h -c $$f -o $(BUILD)/$$(basename $$f .cpp).o || exit 1; done
	$(CXX) $(CXXFLAGS) $(BUILD)/*.o -o $@ -pthread
