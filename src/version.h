// The program's version: the one place where it is written down. The code (common.h) and the resource file
// (app.rc) both take it from here, and a release on GitHub carries it as its tag ("v2.0.0").
// It continues the numbering of the earlier tool that lived in the same GitHub repository (1.x), so that
// "is there a newer release" has one answer for both.
#ifndef APP_VERSION_H
#define APP_VERSION_H

#define APP_VERSION_MAJOR 2
#define APP_VERSION_MINOR 1
#define APP_VERSION_PATCH 0

#define APP_VERSION_STR2(x) #x
#define APP_VERSION_STR(x) APP_VERSION_STR2(x)
// "2.1.0"
#define APP_VERSION_TEXT APP_VERSION_STR(APP_VERSION_MAJOR) "." APP_VERSION_STR(APP_VERSION_MINOR) "." APP_VERSION_STR(APP_VERSION_PATCH)

#endif
