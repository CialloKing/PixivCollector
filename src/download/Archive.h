#pragma once

#include "network/Transfer.h"
#include "scheduler/Tasks.h"

struct Job
{
    QString database;
    QString scratch;
    qint64 id = 0;
    Run run;
    QString pid;
    int page = 0;
    QNetworkProxy global;
    QNetworkProxy source;
    std::shared_ptr<Network::Budget> budget = std::make_shared<Network::Budget>();
};

using Transfer = decltype(&Network::fetch);
Network::Result archive(const Job &job, Transfer transfer = Network::fetch);
