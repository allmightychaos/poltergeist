// Die Version steht nur hier (app.rc und setup.cpp lesen sie von hier).
// APP_VERSION darf nur ein Test beim Bauen ueberschreiben (build-native.ps1 -TestVersion), nie ein Release.
#ifndef APP_VERSION
#define APP_VERSION "1.0.0"
#endif
#define APP_VERSION_NUM 1,0,0,0
