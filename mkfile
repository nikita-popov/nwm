</$objtype/mkfile

CFLAGS=$CFLAGS -D__plan9__ -p
TARG=nwm
BIN=/$objtype/bin

OFILES=\
	./nwm.$O\

default:V: all

all:V: $O.out

install:V: $BIN/$TARG

clean:V:
	rm -f $TARG

$BIN/$TARG: $O.out
	cp $prereq $BIN/$TARG

$O.out: $OFILES $LIB
	$LD $LDFLAGS -o $target $prereq
