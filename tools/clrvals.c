#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <hivex.h>
int main(int argc,char**argv){
  if(argc<3){fprintf(stderr,"usage: %s hive path\n",argv[0]);return 2;}
  hive_h*h=hivex_open(argv[1],4|8);
  if(!h){perror("open");return 1;}
  hive_node_h n=hivex_root(h);
  char*p=strdup(argv[2]); char*tok;
  for(tok=strtok(p,"\\");tok;tok=strtok(NULL,"\\")){
    n=hivex_node_get_child(h,n,tok);
    if(!n){fprintf(stderr,"no key %s\n",tok);return 3;}
  }
  if(hivex_node_set_values(h,n,0,NULL,0)<0){perror("set_values");return 4;}
  if(hivex_commit(h,NULL,0)<0){perror("commit");return 5;}
  hivex_close(h); return 0;
}
