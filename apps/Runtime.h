#pragma once

#include <QtCore/qglobal.h>

#ifdef PixivCollectorRuntime_EXPORTS
#define COLLECTOR_API Q_DECL_EXPORT
#else
#define COLLECTOR_API Q_DECL_IMPORT
#endif

// 启动器只传递进程参数和退出码，Qt 对象的创建与销毁都留在运行库内。
extern "C" COLLECTOR_API int runDesktop(int argc, char **argv);
extern "C" COLLECTOR_API int runCli(int argc, char **argv);
