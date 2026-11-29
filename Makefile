# 定义时间记录函数
define time_wrapper
	@echo "开始时间: $$(date '+%Y-%m-%d %H:%M:%S.%3N')" && \
	start_time=$$(date +%s%3N) && \
	$(1) && \
	end_time=$$(date +%s%3N) && \
	duration=$$((end_time - start_time)) && \
	echo "结束时间: $$(date '+%Y-%m-%d %H:%M:%S.%3N')" && \
	echo "总计耗时: $$(echo "scale=3; $$duration/1000" | bc) 秒"
endef

# 构建目录（生成器由首次 cmake 配置决定：Makefile / Ninja 都可以）
BUILD_DIR ?= build

# 不管 build/ 里是 Makefile 还是 build.ninja，都用 cmake --build 驱动，
# 避免换用 Ninja（CLion 等 IDE 默认）后 make 直接失败。
.PHONY: xx
xx:
	$(call time_wrapper, \
		cmake -S . -B $(BUILD_DIR) && \
		cmake --build $(BUILD_DIR) -j$$(nproc))

%:
	$(call time_wrapper, \
		cmake -S . -B $(BUILD_DIR) && \
		cmake --build $(BUILD_DIR) --target $@ -j$$(nproc))

clean:
	$(call time_wrapper, \
		if [ -d "$(BUILD_DIR)" ]; then \
			cmake --build $(BUILD_DIR) --target clean; \
		fi)

# 运行单元测试 + 冒烟用例（会先增量构建，避免拿旧二进制跑出假失败）
.PHONY: test
test:
	$(call time_wrapper, \
		cmake -S . -B $(BUILD_DIR) > /dev/null || exit 1; \
		[ -f "$(BUILD_DIR)/CTestTestfile.cmake" ] || { \
			echo "当前构建未启用测试，请用 Debug 构建或 -DCHEN_BUILD_TESTS=ON 重新 configure"; \
			exit 1; \
		}; \
		cmake --build $(BUILD_DIR) -j$$(nproc) && \
		cd $(BUILD_DIR) && ctest -L "unit|smoke" --output-on-failure)

# 运行集成测试（会先构建 server 与 drain_test_module）
.PHONY: test-integration
test-integration:
	$(call time_wrapper, \
		cmake -S . -B $(BUILD_DIR) > /dev/null || exit 1; \
		[ -f "$(BUILD_DIR)/CTestTestfile.cmake" ] || { \
			echo "当前构建未启用测试，请用 Debug 构建或 -DCHEN_BUILD_TESTS=ON 重新 configure"; \
			exit 1; \
		}; \
		cmake --build $(BUILD_DIR) --target server drain_test_module -j$$(nproc) && \
		cd $(BUILD_DIR) && ctest -L integration --output-on-failure)

# 运行 CTest 中注册的全部用例
.PHONY: test-all
test-all:
	$(call time_wrapper, \
		cmake -S . -B $(BUILD_DIR) > /dev/null || exit 1; \
		[ -f "$(BUILD_DIR)/CTestTestfile.cmake" ] || { \
			echo "当前构建未启用测试，请用 Debug 构建或 -DCHEN_BUILD_TESTS=ON 重新 configure"; \
			exit 1; \
		}; \
		cmake --build $(BUILD_DIR) -j$$(nproc) && \
		cd $(BUILD_DIR) && ctest --output-on-failure)

xlsx2bin:
	$(call time_wrapper, python3 tools/scripts/xlsx_to_bin.py tools/xlsx/*.xlsx -o tools/data/data.bin)

xlsx2bin_separate:
	$(call time_wrapper, python3 tools/scripts/xlsx_to_bin.py tools/xlsx/*.xlsx -o tools/data/)

protocol:
	$(call time_wrapper, $(MAKE) -C protocol)

protocol-%:
	$(call time_wrapper, $(MAKE) -C protocol $*)

.PHONY: sdk
sdk:
	@sh package_sdk.sh -v $(if $(version),$(version),1.0.0)

.PHONY: deps deps-sync deps-build deps-package deps-release deps-clean
deps: deps-sync

deps-sync:
	@python3 deps.py sync

deps-build:
	@python3 deps.py build

deps-package:
	@python3 deps.py package

deps-release:
	@python3 deps.py release

deps-clean:
	@python3 deps.py clean
