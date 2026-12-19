// ----------------------------------------------------------------------------
// QtBCrypt
//
// https://github.com/andreybutov/qt-bcrypt
//
// Andrey Butov
// andreybutov@antair.com
//
// ----------------------------------------------------------------------------



#include "qtbcrypt.h"
#include <QRandomGenerator>



extern "C" {
    #include "openwall_crypt/ow-crypt.h"
}



QString QtBCrypt::generateSalt()
{
    const int randomBytesSize = 16;
    char randomBytes[randomBytesSize];
    QtBCrypt::generateRandomBytes(randomBytes, randomBytesSize);

    int iterationCount = 12;

    const char* bcryptPrefix = "$2a$";

    char* salt = crypt_gensalt(bcryptPrefix,
                               iterationCount,
                               randomBytes,
                               randomBytesSize);

    return salt ? salt : "";
}



QString QtBCrypt::hashPassword(const QString& password, const QString& salt)
{
    char output[64];
    QByteArray pw = password.toLocal8Bit();
    QByteArray sl = salt.toLocal8Bit();
    char* hash = crypt_rn(pw.constData(), sl.constData(), output, sizeof(output));
    return hash ? QString::fromLatin1(hash) : QString();
}



void QtBCrypt::generateRandomBytes(char* outBuffer, int bufferSize)
{
    auto *rng = QRandomGenerator::system();
    for (int i = 0; i < bufferSize; ++i) {
        outBuffer[i] = static_cast<char>(rng->bounded(256));
    }
}
