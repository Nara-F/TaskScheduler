MK_DIR := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))
BUILD_DIR := $(MK_DIR)../../build/lab_revs
SRC := $(MK_DIR)bench_driver.cpp
CXXFLAGS := -Wall -Wextra -O2 -DNDEBUG -std=c++17 -pthread

.PHONY: all clean
all: bench_A bench_B bench_C bench_D

bench_A: $(SRC) $(BUILD_DIR)/A_map/build/libtask_scheduler.a
	clang++ $(CXXFLAGS) -I$(BUILD_DIR)/A_map/src/include $^ -o $@

bench_B: $(SRC) $(BUILD_DIR)/B_vector/build/libtask_scheduler.a
	clang++ $(CXXFLAGS) -I$(BUILD_DIR)/B_vector/src/include $^ -o $@

bench_C: $(SRC) $(BUILD_DIR)/C_bitmask+map/build/libtask_scheduler.a
	clang++ $(CXXFLAGS) -I$(BUILD_DIR)/C_bitmask+map/src/include $^ -o $@

bench_D: $(SRC) $(BUILD_DIR)/D_bitmask+vector/build/libtask_scheduler.a
	clang++ $(CXXFLAGS) -I$(BUILD_DIR)/D_bitmask+vector/src/include $^ -o $@

test: $(SRC) $(BUILD_DIR)/A_map/build/libtask_scheduler.a
	clang++ -Wall -Wextra -g -O1 -std=c++17 \
	-fno-omit-frame-pointer \
	-fsanitize=address,undefined \
	-I$(BUILD_DIR)/A_map/src/include -pthread \
	$^ -o $@

clean:
	rm -f bench_A bench_B bench_C bench_D test
