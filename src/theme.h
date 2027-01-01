#pragma once
#include <QtWidgets>
#include <roapi.h>
inline void prepareWindowsUi() {
    // Enumerate installed families without mapping every font. DirectWrite can still render glyphs.
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "windows:fontengine=gdi");
}
// Keep the main thread's Windows Runtime apartment alive through Qt plugin teardown.
struct WindowsApartment {
    // Qt 6.8.3 retains UISettings factories past COM idle DLL collection.
    HMODULE uiModule = LoadLibraryExW(L"Windows.UI.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    HRESULT result = RoInitialize(RO_INIT_SINGLETHREADED);
    ~WindowsApartment() {
        if (SUCCEEDED(result))
            RoUninitialize();
        if (uiModule)
            FreeLibrary(uiModule);
    }
};
void theme(QApplication &app, bool dark = false);
void setDarkMode(bool dark);
void setLabelTone(QLabel *label, const QString &tone);
QComboBox *comboBox();
QSpinBox *spinBox();
