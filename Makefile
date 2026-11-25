CC = aarch64-linux-gcc
LVGL_DIR_NAME ?= lvgl
LVGL_DIR ?= ${shell pwd}
CFLAGS ?= -O3 -g0 -I$(LVGL_DIR)/ -I$(LVGL_DIR)/screen_ui/inlucde -Wall -Wshadow -Wundef -Wmissing-prototypes -Wno-discarded-qualifiers -Wall -Wextra -Wno-unused-function -Wno-error=strict-prototypes -Wpointer-arith -fno-strict-aliasing -Wno-error=cpp -Wuninitialized -Wmaybe-uninitialized -Wno-unused-parameter -Wno-missing-field-initializers -Wtype-limits -Wsizeof-pointer-memaccess -Wno-format-nonliteral -Wno-cast-qual -Wunreachable-code -Wno-switch-default -Wreturn-type -Wmultichar -Wformat-security -Wno-ignored-qualifiers -Wno-error=pedantic -Wno-sign-compare -Wno-error=missing-prototypes -Wdouble-promotion -Wclobbered -Wdeprecated -Wempty-body -Wtype-limits -Wstack-usage=2048 -Wno-unused-value -Wno-unused-parameter -Wno-missing-field-initializers -Wuninitialized -Wmaybe-uninitialized -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wtype-limits -Wsizeof-pointer-memaccess -Wno-format-nonliteral -Wpointer-arith -Wno-cast-qual -Wmissing-prototypes -Wunreachable-code -Wno-switch-default -Wreturn-type -Wmultichar -Wno-discarded-qualifiers -Wformat-security -Wno-ignored-qualifiers -Wno-sign-compare
# 生成头文件依赖，避免改了结构体/头文件后旧 .o 不重编导致 ABI 不一致
CFLAGS += -MMD -MP
LDFLAGS ?= -lm -pthread
BIN = demo

OBJDIR := build


#Collect the files to compile
MAINSRC = ./main.c

include $(LVGL_DIR)/lvgl/lvgl.mk
include $(LVGL_DIR)/lv_drivers/lv_drivers.mk

CSRCS += $(LVGL_DIR)/mouse_cursor_icon.c
CSRCS += $(shell find $(LVGL_DIR)/screen_ui -name "*.c")
# 中文输入法插件：只收集 src 下的实现、词库与 cJSON
CSRCS += $(shell find $(LVGL_DIR)/lv_chinese_ime/src -name "*.c")
# CSRCS += $(shell find $(LVGL_DIR)/my_screen/src -name "*.c")

OBJEXT ?= .o


# 所有 .o 平铺到 build/ 下
COBJS   = $(addprefix $(OBJDIR)/, $(notdir $(CSRCS:.c=$(OBJEXT))))
AOBJS   = $(addprefix $(OBJDIR)/, $(notdir $(ASRCS:.S=$(OBJEXT))))
MAINOBJ = $(OBJDIR)/main.o

SRCS = $(ASRCS) $(CSRCS) $(MAINSRC)
OBJS = $(AOBJS) $(COBJS)

# lvgl 的 .mk 已经用 VPATH 指好了它自己那些裸文件名所在的目录；
# 这里再把"绝对路径源文件"所在目录补进 VPATH，保证 notdir 之后还能找到它们
VPATH += $(sort $(dir $(CSRCS) $(ASRCS)))

## MAINOBJ -> OBJFILES

all: default

# 模式规则：%.c 通过 VPATH 去各个源目录里找，编译结果统一放到 build/
$(OBJDIR)/%.o: %.c
	@mkdir -p $(OBJDIR)
	@$(CC) $(CFLAGS) -c $< -o $@
	@echo "CC $<"

default: $(AOBJS) $(COBJS) $(MAINOBJ)
	$(CC) -o $(BIN) $(MAINOBJ) $(AOBJS) $(COBJS) $(LDFLAGS)

clean:
	rm -f $(BIN)
	rm -rf $(OBJDIR)

# 自动引入 gcc 生成的头文件依赖（.d 文件）
-include $(OBJS:.o=.d) $(MAINOBJ:.o=.d)