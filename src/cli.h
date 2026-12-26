#pragma once

#include <QStringList>

namespace Spool {

// Returns true when `args` asks for a headless CLI command (`status`, `log`,
// `diff`, `rewind`, `snapshot`, `--help`, `--version`) that should run without
// connecting to a Wayland display.
bool isHeadlessCliCommand(int argc, char *argv[]);

// Executes the headless CLI subcommand, printing output to stdout and errors
// to stderr. Returns process exit code (0 or 1).
int runCli(const QStringList &args, const QString &stateRoot = {});

} // namespace Spool
