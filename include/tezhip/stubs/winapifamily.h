/* Tezhip's stand-in for the Windows SDK's winapifamily.h: every API partition is a desktop's. */
#pragma once
#define WINAPI_FAMILY_PARTITION(partitions) 1
#define WINAPI_PARTITION_DESKTOP 1
#define WINAPI_PARTITION_APP 1
#define WINAPI_PARTITION_GAMES 1
