#ifndef SKYRECOM_D3D9_SHIM_OBJBASE_H
#define SKYRECOM_D3D9_SHIM_OBJBASE_H

#if defined(_WIN32)
#include_next <objbase.h>
#else

#include "windows.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef PURE
#ifdef __cplusplus
#define PURE = 0
#else
#define PURE
#endif
#endif

#ifndef STDMETHODCALLTYPE
#define STDMETHODCALLTYPE
#endif

#define interface struct

#ifdef __cplusplus
#define THIS_
#define THIS void
#define DECLARE_INTERFACE_(iface, baseiface) interface iface : public baseiface
#define STDMETHOD(method) virtual HRESULT STDMETHODCALLTYPE method
#define STDMETHOD_(type, method) virtual type STDMETHODCALLTYPE method
#else
#define THIS_ INTERFACE *This,
#define THIS INTERFACE *This
#define DECLARE_INTERFACE_(iface, baseiface) \
    typedef struct iface { struct iface##Vtbl *lpVtbl; } iface; \
    typedef struct iface##Vtbl iface##Vtbl; \
    struct iface##Vtbl
#define STDMETHOD(method) HRESULT (STDMETHODCALLTYPE *method)
#define STDMETHOD_(type, method) type (STDMETHODCALLTYPE *method)
#endif

#ifndef IUNKNOWN_DEFINED
#define IUNKNOWN_DEFINED
#ifdef __cplusplus
struct IUnknown {
    virtual HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) = 0;
    virtual ULONG   STDMETHODCALLTYPE AddRef() = 0;
    virtual ULONG   STDMETHODCALLTYPE Release() = 0;
};
#else
typedef struct IUnknown IUnknown;
typedef struct IUnknownVtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IUnknown *This, REFIID riid, void **ppvObject);
    ULONG   (STDMETHODCALLTYPE *AddRef)(IUnknown *This);
    ULONG   (STDMETHODCALLTYPE *Release)(IUnknown *This);
} IUnknownVtbl;
struct IUnknown {
    IUnknownVtbl *lpVtbl;
};
#endif
#endif

#ifdef __cplusplus
}
#endif

#endif /* !_WIN32 */
#endif /* SKYRECOM_D3D9_SHIM_OBJBASE_H */
