#ifndef KR_ActiveObject_H
#define KR_ActiveObject_H

#ifndef __OBJECT_H__
#include "kernel/h/object.h"
#endif

#include "kernel/h/s_debug.h"
class  KR_ActiveObject;

typedef enum ST_TypeEnum
{
   ST_IMPOSSIBLE = 0,
   ST_IGNORE,
   ST_NEW_STATE,
}
ST_Type;

typedef int StateID;


// ============================================================================


class PIN_SaveFile;


typedef struct {
	StateID     m_currentState;
} ActiveObjectData ;


class KR_ActiveObject : public ActiveObjectData
{
    public:
        // ==================================================== Types
       // The active object can be a secondary base. Bind the real method
       // at compile time so MSVC adjusts this for the owning class.
       using Action = void (*)(KR_ActiveObject &, KR_Event &);
       template<class Owner, void (Owner::*Method)(KR_Event &)>
       static void InvokeAction(KR_ActiveObject &self, KR_Event &event)
       {
           (static_cast<Owner &>(self).*Method)(event);
       }
       typedef KR_ActiveObject* (*NewFunction)(void);

       typedef struct
       {
          KR_EventLabel  label;
          int            type;
          int            state;
          Action         action;
       }
          StateTransitionTableElem;

       class StateElem
       {
       friend class KR_ActiveObject;
       protected:
          int                        qnty;
          StateTransitionTableElem  *tableRow;
       public:
          StateElem(int l_qnty, StateTransitionTableElem  *l_tableRow )
          {
              s_ASSERT( l_tableRow!=NULL, "StateElem" );
              qnty       = l_qnty;
              tableRow   = l_tableRow;
          }
       };

 
        // ==================================================== Functions

                    KR_ActiveObject();
       virtual void loadStateTransitionTable() = 0;
       virtual void resetState();
    protected:
       int         m_stateQnty;

       StateElem  *m_stateTable;
       

    public:
       int         eventHandler( KR_Event &event );

	bool	dump(PIN_SaveFile & sf);
	bool	load(PIN_SaveFile & );


};

// ===================================================================== MACROS

#define EVENT_IS_IMPOSSIBLE       ST_IMPOSSIBLE, 0, nullptr
#define EVENT_IS_IGNORED          ST_IGNORE,     0, nullptr

#define MAX_OBJECT_NAME_LENGTH 128

#endif

/* End of file ACTIVE.H */