from tabulate import tabulate
import psycopg2 as pg
from psycopg2 import sql
from parse import *

class PGShell:
    def __init__(self, hostname, port, database, username, password) -> None:
        self.hostname = hostname
        self.port = port
        self.database = database
        self.username = username
        self.password = password
        self.conn, self.cursor = self.connectDB()
                  
    def __del__(self) -> None:
        if self.cursor:
            self.cursor.close()
        if self.conn:
            self.conn.close()
            
    def connectDB(self):
        """
        Establish a connection to PostgreSQL and return
        (connection, cursor).
        """
        try:
            # TODO: Create database connection (conn) and cursor
            conn = pg.connect(database=self.database,user=self.username,password=self.password)
            cursor = conn.cursor()
            
            return conn, cursor
        except Exception as e:
            print(e)
    
    def loadSchema(self, filename):
        """
        Load SQL schema from a file.
        """
        try:
            # TODO: Read file and execute SQL
            pass
        except Exception as e:
            self.conn.rollback()
            print(e)

    def getTables(self):
        try:
            # TODO: List of (non-system) tables from the PostgreSQL information schema
            query= """
                SELECT DISTINCT table_name
                FROM information_schema.tables
                WHERE table_type = 'BASE TABLE'
                AND table_schema NOT IN ('pg_catalog', 'information_schema')
                ORDER BY table_name;
            """
            self.cursor.execute(query)
            result = []
            result=self.cursor.fetchall()
            print(tabulate(result, headers=["tables"], tablefmt="grid"))
        except Exception as e:
            self.conn.rollback()
            print(e)

    def printForeignKeys(self):
        try:
           #TODO: List all foreign key dependencies Outputs pairs (r, s) where r references s
            query= """
                SELECT DISTINCT
                    tc.table_name   AS r,
                    ccu.table_name  AS s
                FROM information_schema.table_constraints tc
                JOIN information_schema.constraint_column_usage ccu
                    ON  ccu.constraint_name = tc.constraint_name
                        AND ccu.constraint_schema = tc.constraint_schema
                WHERE  tc.constraint_type = 'FOREIGN KEY'
                        AND tc.table_schema NOT IN ('pg_catalog', 'information_schema')
                        AND ccu.table_schema NOT IN ('pg_catalog', 'information_schema')
                ORDER BY r, s;
            """
            self.cursor.execute(query)
            result = []
            result=self.cursor.fetchall()
            print(tabulate(result, headers=["r", "s"], tablefmt="grid"))
        except Exception as e:
            self.conn.rollback()
            print(e)

    def print_fk_toposort(self):
        try:
            #TODO: Print all tables in topological order using recursive SQL based on foreign key dependencies
            query="""
                WITH RECURSIVE
                fk AS (
                    SELECT
                        tc.table_name  AS r,
                        ccu.table_name AS s
                    FROM information_schema.table_constraints tc
                    JOIN information_schema.constraint_column_usage ccu
                        ON ccu.constraint_name = tc.constraint_name
                    AND ccu.constraint_schema = tc.constraint_schema
                    WHERE tc.constraint_type = 'FOREIGN KEY'
                    AND tc.table_schema NOT IN ('pg_catalog', 'information_schema')
                    AND ccu.table_schema NOT IN ('pg_catalog', 'information_schema')
                ),
                relations AS (
                    SELECT DISTINCT table_name
                    FROM information_schema.tables
                    WHERE table_schema NOT IN ('pg_catalog', 'information_schema')
                    AND table_type = 'BASE TABLE'
                ),
                base AS (
                    SELECT
                        table_name,
                        0 AS depth
                    FROM relations
                    WHERE table_name NOT IN (SELECT r FROM fk_edges)
                ),
                depths AS (
                    SELECT
                        table_name,
                        depth
                    FROM base

                    UNION ALL

                    SELECT
                        e.r AS table_name,
                        d.depth + 1 AS depth
                    FROM depths d
                    JOIN fk_edges e
                    ON e.s = d.table_name
                ),
                final_depths AS (
                    SELECT
                        table_name,
                        MAX(depth) AS depth
                    FROM depths
                    GROUP BY table_name
                )
                SELECT
                    table_name
                FROM final_depths
                ORDER BY depth, table_name;
            """
            
            self.cursor.execute(query)
            result = []
            result=self.cursor.fetchall()
            print(tabulate(result, headers=["tables"], tablefmt="grid"))
        except Exception as e:
            self.conn.rollback()
            print(e)

dbconn = None

# Command Parsing: DO NOT CHANGE ANYTHING BELOW THIS LINE
def parse_cmd(cmd):
    global dbconn
    cmd = str(cmd)

    if cmd.startswith("\\connect"):
        p = cmd.split()
        dbconn = PGShell(p[1], p[2], p[3], p[4], p[5])

    elif cmd.startswith("\\ddl"):
        dbconn.loadSchema(cmd.split()[1])

    elif cmd == "\\d":
        dbconn.getTables()

    elif cmd == "\\f":
        dbconn.printForeignKeys()

    elif cmd == "\\s":
        dbconn.print_fk_toposort()

    elif cmd == "\\q":
        exit()

    else:
        raise Exception("Invalid Command")


def main():
    while True:
        cmd = input("pgshell# ").strip()
        parse_cmd(cmd)

if __name__ == '__main__':
    main()