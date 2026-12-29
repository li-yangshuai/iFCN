#pragma once

#include <QTcpServer>
#include <QTcpSocket>
#include <cassert>

// Local Chat Completions fixture. Never use a configured external service.
struct Service {
    QTcpServer server;
    QByteArray endpoint, headers, body;
    QByteArray answer = R"({"choices":[{"message":{"content":"设计草稿"},"finish_reason":"stop"}]})";
    QByteArray status = "200 OK";
    int requests = 0;
    bool hold = false;

    Service()
    {
        assert(server.listen(QHostAddress::LocalHost));
        endpoint = "http://127.0.0.1:" + QByteArray::number(server.serverPort()) + "/v1/chat/completions";
        QObject::connect(&server, &QTcpServer::newConnection, &server, [this] {
            auto *socket = server.nextPendingConnection();
            QObject::connect(socket, &QTcpSocket::readyRead, socket, [this, socket, buffer = QByteArray()]() mutable {
                buffer += socket->readAll();
                const int split = buffer.indexOf("\r\n\r\n");
                if (split < 0) return;
                int length = -1;
                for (const auto &line : buffer.left(split).toLower().split('\n'))
                    if (line.startsWith("content-length:")) length = line.mid(15).trimmed().toInt();
                assert(length > 0);
                if (buffer.size() < split + 4 + length) return;
                headers = buffer.left(split);
                body = buffer.mid(split + 4, length);
                buffer.clear();
                ++requests;
                if (hold) return;
                socket->write("HTTP/1.1 " + status + "\r\nContent-Type: application/json\r\n"
                              "Connection: close\r\nContent-Length: " + QByteArray::number(answer.size()) +
                              "\r\n\r\n" + answer);
                socket->disconnectFromHost();
            });
        });
    }
};
