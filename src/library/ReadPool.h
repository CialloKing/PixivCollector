#pragma once

#include <QThread>
#include <QThreadPool>

// 本地图像任务有独立的并发上限，给界面和数据库线程留出余量，避免挤占全局任务池。
inline int localReadThreads()
{
    return qBound(1, QThread::idealThreadCount() - 1, 12);
}
