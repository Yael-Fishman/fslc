CC = gcc
CFLAGS = -Wall -Wextra -Werror -std=c11 -g
LDFLAGS =

SRC_DIR = src
TEST_DIR = tests
FSM_DIR = fsm

# Source lists will grow as modules are implemented in Phases 1-4
SRCS =
OBJS = $(SRCS:.c=.o)

.PHONY: all test clean setup-fsm

all:
	@echo "Skeleton Makefile ready. Compiler sources will be added in Phase 1."

setup-fsm:
	@if [ ! -d "$(FSM_DIR)" ]; then git clone https://github.com/ashamash/fsm.git "$(FSM_DIR)"; fi
	$(MAKE) -C "$(FSM_DIR)"

test:
	@echo "Unit tests will be added starting in Phase 1."

clean:
	rm -f $(OBJS) fslc test_fslc
	rm -rf *.dSYM
