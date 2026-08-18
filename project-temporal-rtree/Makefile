# Makefile for the temporal_rtree PostgreSQL extension.
#
# Builds the custom temporal_interval type and temporal_rtree access method.
# temporal_rtree--1.0.sql also installs helper functions that create native
# PostgreSQL GiST/B-tree indexes for the SQL-only tstzrange workflow.
#
# Typical workflow:
#
#   make clean
#   make
#   sudo make install
#
# Then, from psql:
#
#   DROP EXTENSION IF EXISTS temporal_rtree CASCADE;
#   CREATE EXTENSION temporal_rtree;

EXTENSION       = temporal_rtree
MODULE_big      = temporal_rtree
OBJS            = temporal_rtree.o \
                  temporal_rtree_build.o \
                  temporal_rtree_cost.o \
                  temporal_rtree_insert.o \
                  temporal_rtree_page.o \
                  temporal_rtree_scan.o \
                  temporal_rtree_vacuum.o
DATA            = temporal_rtree--1.0.sql

PG_CONFIG       = /usr/local/pgsql/bin/pg_config
PGXS            := $(shell $(PG_CONFIG) --pgxs)
include $(PGXS)
