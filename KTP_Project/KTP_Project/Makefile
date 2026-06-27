
# Makefile – KTP Socket Mini Project
# CS39006: Networks Laboratory - Spring 2025-26
#Group Details:
#Member 1 Name: <Smriti>
#Member 1 Roll number: <23CS30053>
#Member 2 Name: <Sangeeta Kumari Mandal>
#Member 2 Roll number: <23CS30047>

CC      = gcc
CFLAGS  = -Wall -Wextra -g -pthread
AR      = ar
ARFLAGS = rcs

# Static library 
LIB     = libksocket.a
LIB_OBJ = ksocket.o

# Executables 
INIT_EXE  = initksocket
USER1_EXE = user1
USER2_EXE = user2

.PHONY: all clean lib init users

all: lib init users

# Build the static library
lib: $(LIB)

$(LIB): $(LIB_OBJ)
	$(AR) $(ARFLAGS) $@ $^
	@echo "Built static library: $(LIB)"

$(LIB_OBJ): ksocket.c ksocket.h
	$(CC) $(CFLAGS) -c ksocket.c -o $@

# Build the init process
init: $(INIT_EXE)

$(INIT_EXE): initksocket.c $(LIB) ksocket.h
	$(CC) $(CFLAGS) initksocket.c -L. -lksocket -o $@ -pthread
	@echo "Built: $(INIT_EXE)"

# Build user1 and user2
users: $(USER1_EXE) $(USER2_EXE)

$(USER1_EXE): user1.c $(LIB) ksocket.h
	$(CC) $(CFLAGS) user1.c -L. -lksocket -o $@ -pthread
	@echo "Built: $(USER1_EXE)"

$(USER2_EXE): user2.c $(LIB) ksocket.h
	$(CC) $(CFLAGS) user2.c -L. -lksocket -o $@ -pthread
	@echo "Built: $(USER2_EXE)"

clean:
	rm -f $(LIB_OBJ) $(LIB) $(INIT_EXE) $(USER1_EXE) $(USER2_EXE)
	@echo "Clean done."
