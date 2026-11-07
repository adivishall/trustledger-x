```cpp
#include <iostream>
#include <fstream>
#include <sstream>
#include <iomanip>
#include <string>
#include <openssl/sha.h>

using namespace std;

// Base Class
class Transaction
{
protected:
    string id;
    string name;
    string amount;

public:

    Transaction(string i, string n, string a)
    {
        id = i;
        name = n;
        amount = a;
    }

    virtual string getType()
    {
        return "Transaction";
    }

    string getData()
    {
        return id + "|" + name + "|" + amount + "|" + getType();
    }
};


// Derived Class
class CreditTransaction : public Transaction
{
public:

    CreditTransaction(string i, string n, string a)
    : Transaction(i, n, a)
    {
    }

    string getType()
    {
        return "Credit";
    }
};


// Derived Class
class DebitTransaction : public Transaction
{
public:

    DebitTransaction(string i, string n, string a)
    : Transaction(i, n, a)
    {
    }

    string getType()
    {
        return "Debit";
    }
};


// Hash Class
class HashManager
{
public:

    string generateHash(string data)
    {
        unsigned char hash[SHA256_DIGEST_LENGTH];

        SHA256(
            reinterpret_cast<const unsigned char*>(data.c_str()),
               data.length(),
               hash
        );

        stringstream ss;

        for (int i = 0; i < SHA256_DIGEST_LENGTH; i++)
        {
            ss << hex
            << setw(2)
            << setfill('0')
            << (int)hash[i];
        }

        return ss.str();
    }

    string getStartingHash()
    {
        return "0000000000000000000000000000000000000000000000000000000000000000";
    }
};


// File Handling Class
class FileManager
{
private:
    string filename;

public:

    FileManager(string file)
    {
        filename = file;
    }

    string getLastHash(HashManager &hashManager)
    {
        ifstream input(filename);

        string line;
        string lastLine;

        while (getline(input, line))
        {
            if (!line.empty())
                lastLine = line;
        }

        input.close();

        if (!lastLine.empty())
        {
            size_t position = lastLine.find("|HASH:");

            if (position != string::npos)
            {
                return lastLine.substr(position + 6);
            }
        }

        return hashManager.getStartingHash();
    }

    void saveTransaction(
        string transactionData,
        string previousHash,
        string currentHash
    )
    {
        ofstream output(filename, ios::app);

        output << transactionData
        << "|PREV:" << previousHash
        << "|HASH:" << currentHash
        << endl;

        output.close();
    }

    void displayTransactions()
    {
        ifstream input(filename);

        if (!input)
        {
            cout << "\nNo transaction file found.\n";
            return;
        }

        string line;

        cout << "\n========== TRANSACTION LOG ==========\n";

        while (getline(input, line))
        {
            cout << line << endl;
        }

        input.close();
    }

    ifstream openFile()
    {
        return ifstream(filename);
    }
};


// Main Logger Class
class TransactionLogger
{
private:
    FileManager file;
    HashManager hash;

public:

    TransactionLogger()
    : file("transactions.txt")
    {
    }

    void addTransaction()
    {
        string id;
        string name;
        string amount;
        string type;

        cout << "\nEnter Transaction ID: ";
        cin >> id;

        cout << "Enter Customer Name: ";
        cin >> name;

        cout << "Enter Amount: ";
        cin >> amount;

        cout << "Enter Transaction Type (Credit/Debit): ";
        cin >> type;


        Transaction *transaction;


        if (type == "Credit" || type == "credit")
        {
            transaction =
            new CreditTransaction(id, name, amount);
        }
        else if (type == "Debit" || type == "debit")
        {
            transaction =
            new DebitTransaction(id, name, amount);
        }
        else
        {
            cout << "\nInvalid transaction type.\n";
            return;
        }


        string transactionData =
        transaction->getData();


        string previousHash =
        file.getLastHash(hash);


        string hashData =
        transactionData + "|" + previousHash;


        string currentHash =
        hash.generateHash(hashData);


        file.saveTransaction(
            transactionData,
            previousHash,
            currentHash
        );


        cout << "\nTransaction added successfully.\n";
        cout << "Hash: " << currentHash << endl;


        delete transaction;
    }


    void viewTransactions()
    {
        file.displayTransactions();
    }


    void verifyTransactions()
    {
        ifstream input = file.openFile();

        if (!input)
        {
            cout << "\nTransaction file not found.\n";
            return;
        }

        string line;

        string previousHash =
        hash.getStartingHash();

        int recordNumber = 1;

        bool valid = true;


        cout << "\n========== CHAIN VERIFICATION ==========\n";


        while (getline(input, line))
        {
            if (line.empty())
                continue;


            size_t prevPosition =
            line.find("|PREV:");

            size_t hashPosition =
            line.find("|HASH:");


            if (prevPosition == string::npos ||
                hashPosition == string::npos)
            {
                cout << "\nRecord "
                << recordNumber
                << ": INVALID FORMAT";

                valid = false;

                recordNumber++;

                continue;
            }


            string transactionData =
            line.substr(0, prevPosition);


            string storedPreviousHash =
            line.substr(
                prevPosition + 6,
                hashPosition - (prevPosition + 6)
            );


            string storedHash =
            line.substr(hashPosition + 6);


            string hashData =
            transactionData + "|" + storedPreviousHash;


            string calculatedHash =
            hash.generateHash(hashData);


            cout << "\nRecord "
            << recordNumber
            << ": ";


            if (storedPreviousHash != previousHash)
            {
                cout << "CHAIN BROKEN";
                valid = false;
            }
            else if (calculatedHash != storedHash)
            {
                cout << "TAMPERED";
                valid = false;
            }
            else
            {
                cout << "VALID";
            }


            previousHash = storedHash;

            recordNumber++;
        }


        input.close();


        cout << "\n\n========================================";


        if (valid)
        {
            cout << "\nTransaction chain is VALID.";
            cout << "\nNo modification detected.";
        }
        else
        {
            cout << "\nTransaction chain is INVALID.";
            cout << "\nModification, deletion, insertion or";
            cout << "\nreordering may have occurred.";
        }

        cout << endl;
    }
};


// Main Function
int main()
{
    TransactionLogger logger;

    int choice;

    do
    {
        cout << "\n\n========================================\n";
        cout << "   TAMPER-EVIDENT TRANSACTION LOGGER\n";
        cout << "========================================\n";

        cout << "1. Add Transaction\n";
        cout << "2. View Transactions\n";
        cout << "3. Verify Transaction Chain\n";
        cout << "4. Exit\n";

        cout << "Enter your choice: ";

        cin >> choice;


        switch (choice)
        {
            case 1:
                logger.addTransaction();
                break;

            case 2:
                logger.viewTransactions();
                break;

            case 3:
                logger.verifyTransactions();
                break;

            case 4:
                cout << "\nExiting program...\n";
                break;

            default:
                cout << "\nInvalid choice.\n";
        }

    } while (choice != 4);


    return 0;
}
```
