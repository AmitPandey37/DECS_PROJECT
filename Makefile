CC       ?= cc
CFLAGS   ?= -O2 -Wall -Wextra -pthread
CFLAGS   += -Isrc -Iinclude

SRC_DIR  := src
OBJ_DIR  := build

SERVER_LIBS :=
DB_IMPL   := kvdb_stub

PG_CONFIG ?= /opt/homebrew/opt/postgresql@16/bin/pg_config
ifeq ($(PG),1)
PG_INCDIR := $(shell $(PG_CONFIG) --includedir)
PG_LIBDIR := $(shell $(PG_CONFIG) --libdir)
CFLAGS    += -DUSE_PG -I$(PG_INCDIR)
SERVER_LIBS += -L$(PG_LIBDIR) -L$(PG_LIBDIR)/postgresql -lpq
DB_IMPL   := kvdb_pg
endif

SERVER_SRCS := $(SRC_DIR)/server.c \
               $(SRC_DIR)/threadpool.c \
               $(SRC_DIR)/cache.c \
               $(SRC_DIR)/$(DB_IMPL).c
SERVER_OBJS := $(patsubst $(SRC_DIR)/%.c,$(OBJ_DIR)/%.o,$(SERVER_SRCS))

LOADGEN_SRCS := $(SRC_DIR)/loadgen.c
LOADGEN_OBJS := $(patsubst $(SRC_DIR)/%.c,$(OBJ_DIR)/%.o,$(LOADGEN_SRCS))

.PHONY: all clean format

all: kvserver loadgen

kvserver: $(SERVER_OBJS)
	$(CC) $(CFLAGS) -o $@ $(SERVER_OBJS) $(SERVER_LIBS)

loadgen: $(LOADGEN_OBJS)
	$(CC) $(CFLAGS) -o $@ $(LOADGEN_OBJS) -lcurl

$(OBJ_DIR):
	mkdir -p $(OBJ_DIR)

$(OBJ_DIR)/%.o: $(SRC_DIR)/%.c | $(OBJ_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -rf $(OBJ_DIR) kvserver loadgen
