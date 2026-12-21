/**********************************************************************************************
 * @Copyright(c) 2026, Chengdu vcaresensor Microelectronics Corporation. All rights reserved.
 * @Author: Tse
 * @Date: 2026-04-28 09:57:57
 * @LastEditTime: 2026-09-28 14:02:04
 * @LastEditors: Tse
 * @Description: 
 **********************************************************************************************/
#include "vcare_common_interface.h"


void *VCARE_MEMSET(void *dest, int set, unsigned int n)
{
	if (dest == NULL || n <= 0)
	{
		return NULL;
	}
	char *pdest = (char *)dest;
	while (n-- > 0)
	{
		*pdest++ = set;
	}
	return dest;
}

void *VCARE_MEMCPY(void *dest, void *src, unsigned int n)
{
	if (dest == NULL || src == NULL)
	{
		return NULL;
	}
	char *pdest = (char *)dest;
	char *psrc = (char *)src;
	while (n--)
	{
		*pdest++ = *psrc++;
	}
	return dest;
}
unsigned int VCARE_GET_U32(unsigned char *buf, unsigned char numOfBytes)
{
	unsigned int data = 0;
	while(numOfBytes--){
		data <<= 8;
		data |= *buf++;
	}
	return data;
}

unsigned int VCARE_TAKE_U32(unsigned char **pp, unsigned char numOfBytes)
{
	const unsigned char* buf = *pp;
	*pp += numOfBytes;
	unsigned int data = 0;
	while(numOfBytes--){
		data <<= 8;
		data |= (*buf++);
	}
	return data;
}
int VCARE_TAKE_S32( unsigned char **pp, unsigned char numOfBytes)
{
	unsigned int data = VCARE_TAKE_U32(pp,numOfBytes);
	return *(int*)&data;
}

void VCARE_PUT_U32(unsigned char **pp, unsigned int udata32, unsigned char numOfBytes)
{
	unsigned char *buf = *pp;
	*pp += numOfBytes;
	while(numOfBytes--){
		buf[numOfBytes]=udata32;
		udata32>>=8;
	}
}

/* 2^(n/8) */
static const int exponent_tab[] = {
	1000, 1091, 1189, 1297,
	1414, 1542, 1682, 1834,
	2000};
unsigned int vcare_I_exponent_func( unsigned short base_i, unsigned char data_i)
{
	unsigned char data_h = (data_i >> 4) & 0xf;
	unsigned char data_l = (data_i >> 0) & 0x7;
	return (base_i * (1 << data_h) * exponent_tab[data_l]) / 1000;
}
unsigned int vcare_R_exponent_func( unsigned short base_r, unsigned char data_r)
{
	unsigned char data_h = data_r / 2;
	unsigned char data_l = data_r % 2;
	unsigned short data_l_value = (data_l) ? (exponent_tab[4]) : (exponent_tab[0]);
	return (base_r * (1 << data_h) * data_l_value) / 1000;
}



