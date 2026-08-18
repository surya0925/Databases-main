import React, { useState } from 'react';
import { View, Text, TextInput, TouchableOpacity, StyleSheet, Alert, ScrollView, KeyboardAvoidingView, Platform } from 'react-native';
import { SafeAreaView } from 'react-native-safe-area-context';
import { useRouter, Stack } from 'expo-router';
import { apiCall } from '../utils/api';

export default function Checkout() {
    // TODO: Define state variables (address, loading)
    const router = useRouter();
    const [address, setAddress] = useState({
        street: '',
        city: '',
        state: '',
        pincode: ''
    });

    const [loading, setLoading] = useState(false);

    const placeOrder = async () => {
        // TODO: Implement placeOrder
        // 1. Validate that all address fields are filled
        // 2. Call API '/place-order' with address data
        // 3. On success, show alert and navigate to home ('/(tabs)')
        if (!address.street || !address.city || !address.state || !address.pincode || address.pincode.length !== 6) {
            Alert.alert('Error', 'Please fill all address fields correctly (Pincode should be 6 digits)');
            return;
        }
        try {
            setLoading(true);
            await apiCall('/place-order', {
                method: 'POST',
                body: {address}
            });
            Alert.alert('Success', 'Order placed successfully');
            router.replace('/(tabs)');
        } catch (error: any) {
    console.log("PLACE ORDER ERROR:", error);
    Alert.alert('Error', JSON.stringify(error));
}finally{
            setLoading(false);
        }
    };

    return (
        <SafeAreaView edges={['bottom', 'left', 'right']} style={styles.container}>
            <Stack.Screen options={{ title: 'Checkout', headerShown: true, headerBackTitle: 'Back' }} />
            <KeyboardAvoidingView
                behavior={Platform.OS === 'ios' ? 'padding' : undefined}
                style={styles.container}
            >
                <ScrollView contentContainerStyle={styles.scrollContainer}>
                    <Text style={styles.title}>Shipping Address</Text>

                    {/* 
                        TODO: Implement Shipping Address Form 
                        1. Create TextInput for Street
                        2. Create TextInput for City
                        3. Create a Row with TextInputs for State and Pincode
                        4. Bind all inputs to the address state
                    */}
                    <TextInput
                        placeholder="Street"
                        value={address.street}
                        onChangeText={(text) =>
                            setAddress(prev => ({ ...prev, street: text }))
                        }
                        style={styles.input}
                    />
                    <TextInput
                        placeholder="City"
                        value={address.city}
                        onChangeText={(text) =>
                            setAddress(prev => ({ ...prev, city: text }))
                        }
                        style={styles.input}
                    />

                    <View style={styles.row}>

                        <TextInput
                            placeholder="State"
                            value={address.state}
                            onChangeText={(text) =>
                                setAddress(prev => ({ ...prev, state: text }))
                            }
                            style={[styles.input, styles.halfInput]}
                        />

                        <TextInput
                            placeholder="Pincode"
                            keyboardType="numeric"
                            value={address.pincode}
                            onChangeText={(text) =>
                                setAddress(prev => ({ ...prev, pincode: text }))
                            }
                            style={[styles.input, styles.halfInput]}
                        />

                    </View>
                    {/* 
                        TODO: Implement Place Order Button
                        1. Create a TouchableOpacity
                        2. Call placeOrder on press
                        3. Disable button while loading
                        4. Show 'Placing Order...' text when loading
                    */}
                    <TouchableOpacity
                        style={[styles.orderButton, loading && styles.disabledButton]}
                        onPress={placeOrder}
                        disabled={loading}
                    >
                        <Text style={styles.orderButtonText}>
                            {loading ? 'Placing Order...' : 'Place Order'}
                        </Text>
                    </TouchableOpacity>
                </ScrollView>
            </KeyboardAvoidingView>
        </SafeAreaView>
    );
}

// TODO: Define styles
const styles = StyleSheet.create({

    container: {
        flex: 1
    },

    scrollContainer: {
        padding: 20
    },

    title: {
        fontSize: 20,
        fontWeight: 'bold',
        marginBottom: 20
    },

    input: {
        borderWidth: 1,
        borderColor: '#ccc',
        borderRadius: 6,
        padding: 12,
        marginBottom: 15
    },

    row: {
        flexDirection: 'row',
        gap: 10
    },

    halfInput: {
        flex: 1
    },

    orderButton: {
        backgroundColor: '#007AFF',
        padding: 15,
        borderRadius: 6,
        alignItems: 'center',
        marginTop: 10
    },

    disabledButton: {
        opacity: 0.6
    },

    orderButtonText: {
        color: 'white',
        fontWeight: 'bold',
        fontSize: 16
    }

});