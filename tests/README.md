# Regression tests

`tests.exe` is a separate C++98 test executable. It is not linked into `harness.exe` or `harness_gui.exe`, and it does not add test-framework dependencies to the production executables.

Build the test executable:

```bat
mingw32-make.exe tests
```

Build and run the regression suite:

```bat
mingw32-make.exe test
```

You can also run the built executable directly:

```bat
.\tests.exe
```

Run the tests from a writable directory. Fixtures are created in a unique `dmm_test_*` directory and removed afterward.

The suite covers XML configuration and `auto_mode`, approval allow/deny behavior, dry-run approval bypasses, workspace content search, protected and binary files, result limits, output capping, and the existing filename search.

Manual Windows 9x checks remain necessary for native GUI dialogs, console input wrapping, compiler execution, and search performance on the target machine.
