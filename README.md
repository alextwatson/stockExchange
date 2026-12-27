# stockExchange

A mock stock exchange written in K&R C.

    make        # build
    make run    # build and run
    make clean  # remove build output

## Style

- K&R (pre-ANSI) function definitions: parameter types are declared between
  the parameter list and the body.
- Function declarations have no prototypes (`int add();`), so the compiler does
  not check argument counts or types at call sites.
- Compiled as C89: `/* */` comments, and variables declared at the top of a block.
