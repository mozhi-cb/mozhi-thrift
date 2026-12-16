CXX ?= c++
CXXFLAGS ?= -O2 -std=c++17 -Wall -Wextra -Wpedantic
NATIVE_BUILD := build/native
NATIVE_TEST := $(NATIVE_BUILD)/protocol_test
MZX_TEST := $(NATIVE_BUILD)/mzx_module_test
MZX_MODULE := $(NATIVE_BUILD)/mozhi-thrift.so

.PHONY: test-native module-so clean-native

test-native: $(NATIVE_TEST)
	./$(NATIVE_TEST)
	$(MAKE) $(MZX_TEST)
	./$(MZX_TEST)

module-so: $(MZX_MODULE)

$(NATIVE_BUILD):
	mkdir -p $@

$(NATIVE_TEST): native/src/thrift.cpp native/tests/protocol_test.cpp native/include/thrift.hpp | $(NATIVE_BUILD)
	$(CXX) $(CXXFLAGS) -Inative/include native/src/thrift.cpp native/tests/protocol_test.cpp -o $@

$(MZX_TEST): native/src/thrift.cpp native/src/mzx_module.cpp native/tests/mzx_module_test.cpp native/include/thrift.hpp native/include/mzx_abi.h | $(NATIVE_BUILD)
	$(CXX) $(CXXFLAGS) -Inative/include native/src/thrift.cpp native/src/mzx_module.cpp native/tests/mzx_module_test.cpp -o $@

$(MZX_MODULE): native/src/thrift.cpp native/src/mzx_module.cpp native/include/thrift.hpp native/include/mzx_abi.h | $(NATIVE_BUILD)
	$(CXX) $(CXXFLAGS) -fPIC -shared -Inative/include native/src/thrift.cpp native/src/mzx_module.cpp -o $@

clean-native:
	rm -rf $(NATIVE_BUILD)
