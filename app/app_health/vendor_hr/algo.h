
#ifndef __ALGO_H__
#define __ALGO_H__

#include <stdint.h>

typedef enum
{
    SPORT_TYPE_NORMAL =0x00,        
    SPORT_TYPE_RUNNING =0x01,       
    SPORT_TYPE_RIDE_BIKE =0X02,     
    SPORT_TYPE_JUMP_ROPE =0X03,     
    SPORT_TYPE_SWIMMING =0X04,      
    SPORT_TYPE_BADMINTON =0X05,     
    SPORT_TYPE_TABLE_TENNIS=0X06,   
    SPORT_TYPE_TENNIS =0X07,        
    SPORT_TYPE_CLIMBING =0X08,      
    SPORT_TYPE_WALKING =0X09,       
    SPORT_TYPE_BASKETBALL =0X0A,    
    SPORT_TYPE_FOOTBALL =0X0B,      
    SPORT_TYPE_BASEBALL =0X0C,      
    SPORT_TYPE_VOLLEYBALL =0X0D,    
    SPORT_TYPE_CRICKET = 0X0E,      
    SPORT_TYPE_RUGBY = 0X0F,        
    SPORT_TYPE_HOCKEY =0X10,        
    SPORT_TYPE_DANCE = 0X11,        
    SPORT_TYPE_SPINNING = 0X12,     
    SPORT_TYPE_YOGA = 0X13,         
    SPORT_TYPE_SIT_UP =0X14,        
    SPORT_TYPE_TREADMILL =0X15,     
    SPORT_TYPE_GYMNASTICS =0X16,    
    SPORT_TYPE_BOATING = 0X17,      
    SPORT_TYPE_JUMPING_JACK = 0X18, 
    SPORT_TYPE_FREE_TRAINING = 0X19,
    SPORT_TYPE_PERIODIC_MONITORING = 0X1A
} AlgoSportMode;



typedef struct
{
	int x;
	int y;
	int z;
}AlgoAxesData_t;

typedef struct
{
	int 		hrData;
	int			reliability;
    unsigned char      surfaceDetect;
}AlgoOutputData_t;

typedef struct
{
	AlgoAxesData_t	axes;
	int 		ppgSample;
	int			envSample;
}AlgoInputData_t;

void algo_init(void);
void algo_input(AlgoInputData_t *pInputData,int gaptime,AlgoSportMode sportMode,short surfaceRecogMode,short opticalAidMode);
void algo_output(AlgoOutputData_t *pOutputData);





#endif 

