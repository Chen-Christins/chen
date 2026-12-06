/**
 * @file TestEMail.cpp
 * @brief EMail 构造参数（EMailConf）单元测试
 * @author Christins
 * @date 2026-12-06
 * @copyright GPL-3.0
 */
#include "../TestHarness.hpp"

#include "src/Email/EMail.hpp"

#include <string>
#include <vector>

using chen::EMail;
using chen::EMailConf;

CHEN_TEST(email, create_with_conf)
{
    EMailConf conf;
    conf.from_address = "sender@example.com";
    conf.from_passwd = "secret";
    conf.title = "hello";
    conf.body = "world";
    conf.to_address = {"a@example.com", "b@example.com"};
    conf.cc_address = {"cc@example.com"};
    conf.bcc_address = {"bcc@example.com"};

    auto email = EMail::Create(conf);
    CHEN_CHECK(email != nullptr);
    CHEN_CHECK_EQ(email->getFromEMailAddress(), conf.from_address);
    CHEN_CHECK_EQ(email->getFromEMailPasswd(), conf.from_passwd);
    CHEN_CHECK_EQ(email->getTitle(), conf.title);
    CHEN_CHECK_EQ(email->getBody(), conf.body);
    CHEN_CHECK_EQ(email->getToEMailAddress(), conf.to_address);
    CHEN_CHECK_EQ(email->getCcEMailAddress(), conf.cc_address);
    CHEN_CHECK_EQ(email->getBccEMailAddress(), conf.bcc_address);
    CHEN_CHECK(email->getEntitys().empty());
}

CHEN_TEST(email, create_with_conf_optional_recipients_empty)
{
    EMailConf conf;
    conf.from_address = "sender@example.com";
    conf.title = "t";
    conf.body = "b";
    conf.to_address = {"a@example.com"};

    auto email = EMail::Create(conf);
    CHEN_CHECK(email != nullptr);
    CHEN_CHECK(email->getCcEMailAddress().empty());
    CHEN_CHECK(email->getBccEMailAddress().empty());
}

CHEN_TEST(email, legacy_create_still_works)
{
    auto email =
        EMail::Create("sender@example.com", "secret", "title", "body", std::vector<std::string>{"a@example.com"});
    CHEN_CHECK(email != nullptr);
    CHEN_CHECK_EQ(email->getFromEMailAddress(), std::string("sender@example.com"));
    CHEN_CHECK_EQ(email->getTitle(), std::string("title"));
    CHEN_CHECK_EQ(email->getToEMailAddress(), std::vector<std::string>{"a@example.com"});
}

CHEN_TEST_MAIN()
