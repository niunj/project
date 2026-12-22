#pragma once
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <nlohmann/json.hpp>
#include <map>
#include <optional>

namespace vsgraysim::service {
// A session is disposable. The configured account owns its durable workspace.
class AccountDirectory {
    std::map<QByteArray,std::string> owners_;
public:
    void load(const QString& path) {
        if (path.isEmpty()) {
            if (qEnvironmentVariableIsSet("VSGRAYSIM_ACCOUNTS_FILE"))
                throw std::runtime_error("Empty account directory path");
            return;
        }
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly) || file.size()>1024*1024)
            throw std::runtime_error("Cannot open account directory");
        const auto records=nlohmann::json::parse(file.readAll().toStdString());
        if (!records.is_object() || records.empty()) throw std::runtime_error("Invalid account directory");
        for (const auto& [user,hash]:records.items()) {
            if(!QRegularExpression("^[a-z0-9][a-z0-9_-]{0,47}\\z").match(QString::fromStdString(user)).hasMatch()
                || !hash.is_string() || !QRegularExpression("^[a-f0-9]{64}\\z").match(QString::fromStdString(hash.get<std::string>())).hasMatch()
                || !owners_.emplace(QByteArray::fromStdString(hash.get<std::string>()),user).second)
                throw std::runtime_error("Invalid or duplicate account entry");
        }
    }
    bool contains(const std::string& account) const {
        for(const auto& entry:owners_)if(entry.second==account)return true;
        return false;
    }
    size_t size() const { return owners_.size(); }
    bool enabled() const { return !owners_.empty(); }
    std::optional<std::string> identify(const QByteArray& authorization) const {
        if (!enabled()) return std::string{};
        if (!authorization.startsWith("Bearer ") || authorization.size()>256) return {};
        const auto hash=QCryptographicHash::hash(authorization.mid(7),QCryptographicHash::Sha256).toHex();
        const auto found=owners_.find(hash);
        if (found==owners_.end()) return {};
        return found->second;
    }
};
}
