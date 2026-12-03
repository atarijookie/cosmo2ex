# ce_hatari - the CosmosEx device firmware built for the host, for the emulator (see README.md)
#
#   make          - build/cedev_hdd.o  (ACSI / SCSI device as one object, only the ce_dev.h API global) + build/ce_dev_test
#                   build/cedev_cart.o (cartridge, only the ce_cart.h API global) + build/ce_cart_test

HDD_DIR   := ../ce_pico_hdd
CART_DIR  := ../ce_pico_cart
BUILD     := build

CXX       ?= g++
CXXBASE   := -std=gnu++17 -O1 -g -pthread -Wall -Wno-sign-compare -Wno-unused-variable -Wno-unused-but-set-variable \
             -Ishim/include -Iinclude
CXXFLAGS  := $(CXXBASE) -I$(HDD_DIR)
CARTFLAGS := $(CXXBASE) -I$(CART_DIR)

# firmware files used as they are
HDD_SRCS  := connection.cpp command_handling.cpp core1_main_loop.cpp ipc.cpp boot_status.cpp bridge.cpp

# host replacements: shim of Arduino / Pico SDK / Ethernet, utils.cpp, bridge_acsi/scsi.cpp (bus), stubs
HOST_SRCS := shim/arduino_shim.cpp shim/ethernet_shim.cpp src/host_utils.cpp src/host_stubs.cpp src/host_bus.cpp \
             src/hdd_main.cpp

HDD_OBJS  := $(addprefix $(BUILD)/hdd/,$(HDD_SRCS:.cpp=.o))
HOST_OBJS := $(addprefix $(BUILD)/host/,$(notdir $(HOST_SRCS:.cpp=.o)))

# cartridge: firmware files used as they are, + the host replacements (cart_bus.cpp, zz_cart_ram.cpp, utils.cpp, led.cpp,
# fw_update.cpp, sting_net.cpp)
CART_SRCS := connection.cpp cart_protocol.cpp core1_main_loop.cpp ipc.cpp boot_status.cpp ikbd_cart.cpp
CART_HOST := shim/arduino_shim.cpp shim/ethernet_shim.cpp src/host_utils.cpp src/cart_stubs.cpp src/host_cart_bus.cpp \
             src/cart_main.cpp

CART_OBJS  := $(addprefix $(BUILD)/cart/,$(CART_SRCS:.cpp=.o))
CARTH_OBJS := $(addprefix $(BUILD)/cart_host/,$(notdir $(CART_HOST:.cpp=.o)))

all: $(BUILD)/cedev_hdd.o $(BUILD)/ce_dev_test $(BUILD)/cedev_cart.o $(BUILD)/ce_cart_test

$(BUILD)/cart/%.o: $(CART_DIR)/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CARTFLAGS) -MMD -c $< -o $@

$(BUILD)/cart_host/%.o: shim/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CARTFLAGS) -MMD -c $< -o $@

$(BUILD)/cart_host/%.o: src/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CARTFLAGS) -MMD -c $< -o $@

$(BUILD)/cedev_cart.o: $(CART_OBJS) $(CARTH_OBJS) cart_api.syms
	$(CXX) -r -nostdlib -o $(BUILD)/cedev_cart_all.o $(CART_OBJS) $(CARTH_OBJS)
	$(call localize,$(BUILD)/cedev_cart_all.o,cart_api.syms,$@)

$(BUILD)/ce_cart_test: test/ce_cart_test.cpp $(BUILD)/cedev_cart.o
	$(CXX) $(CXXBASE) $^ -o $@

$(BUILD)/hdd/%.o: $(HDD_DIR)/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -MMD -c $< -o $@

$(BUILD)/host/%.o: shim/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -MMD -c $< -o $@

$(BUILD)/host/%.o: src/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -MMD -c $< -o $@

# Make the strong symbols but the API local (objcopy). Weak ones (C++ templates, inline functions - COMDAT groups) stay
# global: the same ones are in both device objects, the linker keeps one copy - made local they'd be discarded anyway.
localize = nm --defined-only -g $(1) | awk '$$2 ~ /^[TDBRCG]$$/ {print $$3}' | grep -vxF -f $(2) > $(3).syms; \
           objcopy --localize-symbols=$(3).syms $(1) $(3)

# one relocatable object, all symbols but the API made local - the firmware globals (debug, settings, connected,
# cmd, ...) would clash with the emulator's own
$(BUILD)/cedev_hdd.o: $(HDD_OBJS) $(HOST_OBJS) api.syms
	$(CXX) -r -nostdlib -o $(BUILD)/cedev_hdd_all.o $(HDD_OBJS) $(HOST_OBJS)
	$(call localize,$(BUILD)/cedev_hdd_all.o,api.syms,$@)

$(BUILD)/ce_dev_test: test/ce_dev_test.cpp $(BUILD)/cedev_hdd.o
	$(CXX) $(CXXFLAGS) $^ -o $@

clean:
	rm -rf $(BUILD)

-include $(HDD_OBJS:.o=.d) $(HOST_OBJS:.o=.d) $(CART_OBJS:.o=.d) $(CARTH_OBJS:.o=.d)

.PHONY: all clean
