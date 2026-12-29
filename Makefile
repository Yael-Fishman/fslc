CC = gcc
CFLAGS = -Wall -Wextra -std=c11 -g
LDFLAGS =

SRC_DIR = src
TEST_DIR = tests
FSM_DIR = fsm

LIB_SRCS = \
	$(SRC_DIR)/common.c \
	$(SRC_DIR)/lexer.c \
	$(SRC_DIR)/ast.c \
	$(SRC_DIR)/parser.c \
	$(SRC_DIR)/sema.c \
	$(SRC_DIR)/regex.c \
	$(SRC_DIR)/eval.c \
	$(SRC_DIR)/machine.c \
	$(SRC_DIR)/sim.c \
	$(SRC_DIR)/emit.c

LIB_OBJS = $(LIB_SRCS:.c=.o)
MAIN_OBJ = $(SRC_DIR)/main.o
TEST_OBJ = $(TEST_DIR)/test_main.o

.PHONY: all test clean setup-fsm strict

all: fslc

strict:
	$(MAKE) clean
	$(MAKE) CFLAGS="$(CFLAGS) -Werror" all test_fslc

fslc: $(LIB_OBJS) $(MAIN_OBJ)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

test_fslc: $(LIB_OBJS) $(TEST_OBJ)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

%.o: %.c
	$(CC) $(CFLAGS) -c -o $@ $<

setup-fsm:
	@if [ ! -d "$(FSM_DIR)" ]; then git clone https://github.com/ashamash/fsm.git "$(FSM_DIR)"; fi
	$(MAKE) -C "$(FSM_DIR)"

test: fslc test_fslc
	./test_fslc
	bash $(TEST_DIR)/run_e2e.sh

clean:
	rm -f $(LIB_OBJS) $(MAIN_OBJ) $(TEST_OBJ) fslc test_fslc
	rm -rf *.dSYM
